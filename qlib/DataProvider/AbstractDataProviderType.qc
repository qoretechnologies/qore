# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProviderType class definition

/* AbstractDataProviderType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! maps type codes to type names
public const hash<string, string> TypeCodeMap = {
    NT_INT: "int",
    NT_STRING: "string",
    NT_BOOLEAN: "bool",
    NT_FLOAT: "float",
    NT_NUMBER: "number",
    NT_BINARY: "binary",
    NT_LIST: "list",
    NT_HASH: "hash",
    NT_OBJECT: "object",
    NT_ALL: "any",
    NT_DATE: "date",
    NT_NULL: "null",
    NT_NOTHING: "nothing",
};

#! maps Qore type name constant values from the @ref Qore::Type "Type" namespace to optimal Qore types names
/** additionally, \c "all" is mapped to \c "any"
*/
public const hash<auto> OptimalQoreDataTypeMap = {
    "int": "int",
    Type::Int: "int",
    Type::String: "string",
    "boolean": "bool",
    Type::Boolean: "bool",
    "double": "float",
    Type::Float: "float",
    Type::Number: "number",
    Type::Binary: "binary",
    Type::List: "list<auto>",
    Type::Hash: "hash<auto>",
    Type::Object: "object",
    Type::Date: "date",
    Type::NullType: "null",
    Type::NothingType: "nothing",
    "all": "any",
};

#! maps Qore type name constant values from the @ref Qore::Type "Type" namespace to optimal Qore types names
/** additionally, \c "all" is mapped to \c "any"
*/
public const OptimalQoreSoftDataTypeMap = OptimalQoreDataTypeMap + {
    "int": "softint",
    Type::Int: "softint",
    Type::String: "softstring",
    "boolean": "softbool",
    Type::Boolean: "softbool",
    "double": "softfloat",
    Type::Float: "softfloat",
    Type::Number: "softnumber",
    Type::List: "softlist<auto>",
    Type::Date: "softdate",
};

#! Maps Qore type name constant values to data type objects
public const hash<auto> DataTypeMap = {
    "int": IntType,
    Type::Int: IntType,
    Type::String: StringType,
    "boolean": BoolType,
    Type::Boolean: BoolType,
    "double": FloatType,
    Type::Float: FloatType,
    Type::Number: NumberType,
    Type::Binary: BinaryType,
    Type::List: AutoListType,
    Type::Hash: AutoHashType,
    Type::Object: ObjectType,
    Type::Date: DateType,
    Type::NullType: Reflection::NullType,
    Type::NothingType: AbstractDataProviderType::nothingType,
    "base64binary": Base64BinaryType,
    "base64urlbinary": Base64UrlBinaryType,
    "hexbinary": HexBinaryType,
    "data": DataType,

    "timeout": TimeoutType,
    "*timeout": TimeoutOrNothingType,

    "softint": SoftIntType,
    "softstring": SoftStringType,
    "softbool": SoftBoolType,
    "softfloat": SoftFloatType,
    "softnumber": SoftNumberType,
    "softdate": SoftDateType,
    "softlist": SoftListType,

    "*softint": SoftIntOrNothingType,
    "*softstring": SoftStringOrNothingType,
    "*softbool": SoftBoolOrNothingType,
    "*softfloat": SoftFloatOrNothingType,
    "*softnumber": SoftNumberOrNothingType,
    "*softdate": SoftDateOrNothingType,
    "*softlist": SoftListOrNothingType,

    "all": AbstractDataProviderType::anyType,
    "any": AbstractDataProviderType::anyType,
    "auto": AbstractDataProviderType::anyType,

    "*int": IntOrNothingType,
    "*integer": IntOrNothingType,
    "*string": StringOrNothingType,
    "*boolean": BoolOrNothingType,
    "*bool": BoolOrNothingType,
    "*double": FloatOrNothingType,
    "*float": FloatOrNothingType,
    "*number": NumberOrNothingType,
    "*binary": BinaryOrNothingType,
    "*list": AutoListOrNothingType,
    "*hash": AutoHashOrNothingType,
    "*object": ObjectOrNothingType,
    "*date": DateOrNothingType,
    "*base64binary": Base64BinaryOrNothingType,
    "*base64urlbinary": Base64UrlBinaryOrNothingType,
    "*hexbinary": HexBinaryOrNothingType,
    "*data": DataOrNothingType,
};

#! Maps type names to class-backed AbstractDataProviderType values not present in @ref DataTypeMap
/** These types (e.g. @c "file", @c "rgbcolor", @c "email") are registered here rather than in
    @ref DataTypeMap because they are not backed by a plain Qore reflection type. The map is kept separate
    from @ref AbstractDataProviderTypeMap so that @ref AbstractDataProviderType::get() can resolve these
    names by string without a recursive constant reference to @ref AbstractDataProviderTypeMap.

    @note The class-backed types listed here must not read @ref AbstractDataProviderTypeMap during their own
    construction (e.g. in field-type definitions): @ref AbstractDataProviderTypeMap merges in this map, so any
    such read closes a constant-initialization cycle (@ref AbstractDataProviderTypeMap -> this map -> the type ->
    @ref AbstractDataProviderTypeMap) that Qore rejects nondeterministically depending on constant commit order.
    Reference the leaf Qore reflection @ref Qore::Type "Type" constants (e.g. \c StringType) directly instead.
    They must also not create a @ref DataProvider::QoreUnionDataType "QoreUnionDataType", which reads
    @ref AbstractDataProviderTypeMap when it is created.

    @since %DataProvider 3.6
*/
public const NamedClassBackedTypeMap = {
    "byte": new QoreSignedByteDataType(),
    "*byte": new QoreSignedByteOrNothingDataType(),
    "softbyte": new QoreSoftSignedByteDataType(),
    "*softbyte": new QoreSoftSignedByteOrNothingDataType(),

    "file": FileDataType,
    "*file": FileOrNothingDataType,

    "unixts": UnixTimestampType,
    "*unixts": UnixTimestampOrNothingType,

    "unixtsms": UnixTimestampMsType,
    "*unixtsms": UnixTimestampMsOrNothingType,

    "epoch": EpochIntToDateType,
    "*epoch": EpochIntToDateOrNothingType,

    "supersoftstring": SuperSoftStringDataType,
    "*supersoftstring": SuperSoftStringOrNothingDataType,

    "ubyte": QoreUnsignedByteDataType,
    "*ubyte": new QoreUnsignedByteOrNothingDataType(),
    "softubyte": new QoreSoftUnsignedByteDataType(),
    "*softubyte": new QoreSoftUnsignedByteOrNothingDataType(),

    "rgbcolor": RgbColorDataType,
    "*rgbcolor": RgbColorOrNothingDataType,

    "email": EmailType,
    "*email": EmailOrNothingType,
    "uri": UriType,
    "*uri": UriOrNothingType,
    "uuid": UuidType,
    "*uuid": UuidOrNothingType,
    "hostname": HostnameType,
    "*hostname": HostnameOrNothingType,
    "ipv4": Ipv4Type,
    "*ipv4": Ipv4OrNothingType,
    "ipv6": Ipv6Type,
    "*ipv6": Ipv6OrNothingType,
    "phone": PhoneType,
    "*phone": PhoneOrNothingType,
};

#! Maps Qore type name constant values to AbstractDataProviderType values
public const AbstractDataProviderTypeMap = (map {$1.key: AbstractDataProviderType::get($1.value)},
    DataTypeMap.pairIterator()) + NamedClassBackedTypeMap;

#! describes type options
public hashdecl DataProviderTypeOptionInfo {
    #! the option value type
    string type;

    #! the description of the option
    string desc;

    #! Flag to publish the option as a <tt>type_option</tt>
    bool publish;
}

#! describes a data type
public hashdecl DataTypeInfo {
    #! The name of the type
    string name;

    #! The display name for the type
    string display_name;

    #! A short description for the type, plain text formatting
    string short_desc;

    #! The description of the type
    string desc;

    #! The type path in the type cache, if known
    *string path;

    #! Output: transformation options supported by the type
    *hash<string, hash<DataProviderTypeOptionInfo>> supported_options;

    #! Output: current transformation option values
    *hash<auto> options;

    #! Output: base type
    string base_type;

    #! Output: can be null / missing?
    bool mandatory;

    #! Output: list of types accepted
    list<string> types_accepted;

    #! Input: list of types returned
    list<string> types_returned;

    #! Any fields supported by the type; will be NOTHING when \a recursive is @ref True
    *hash<string, hash<DataFieldInfo>> fields;

    #! A type description of any element type
    *hash<DataTypeInfo> element_type;

    #! Alternative type descriptions for union types
    /** @since DataProvider 3.5.1
    */
    *list<hash<DataTypeInfo>> union_types;

    #! The default value for the type
    auto default_value;

    #! for enum types; allowed values
    *list<hash<AllowedValueInfo>> allowed_values;

    #! Does the type accept values not defined in allowed_values too?
    bool allowed_values_creatable = False;

    #! for enum types; allowed values for elements for list types
    *list<hash<AllowedValueInfo>> element_allowed_values;

    #! Do elements of the list accept values not defined in element_allowed_values too?
    bool element_allowed_values_creatable = False;

    #! If fields can be added dynamically to the type and if the type will accept any field at runtime
    bool can_manage_fields = False;

    #! Default type for fields not listed in \a fields
    *hash<DataTypeInfo> default_field_type_info;

    #! Required field groups - at least one field in each group must have a value
    /** @since DataProvider 3.1
    */
    *list<list<string>> required_groups;

    #! Unique type identifier
    string unique_key;

    #! Recursive flag
    /** If @ref True, the type is below a description of itself, which has the same \c unique_key, and the fields and the
        element type are not described again
    */
    bool recursive;

    #! Any tags set on the type
    *hash<auto> tags;

    #! Validation constraints of the type, if any
    /** @since DataProvider 3.8
    */
    *hash<DataTypeConstraintInfo> constraints;

    #! @ref True if the type is a soft list type, which converts a single value to a list; @ref False for any other list type
    /** Set only for list types.  A description written by an earlier version does not set it; in such a description, a
        list type is a soft list type if its name is a soft list type name, such as \c "softlist<string>"

        @since DataProvider 3.11
    */
    *bool soft_list;

    #! The key of the type in the type table of a type graph description, if this description is a reference to it
    /** A reference gives the type's name, base type, requiredness, and accepted and returned types; the type is
        described under this key in the \c types member of the @ref DataProvider::DataTypeGraphInfo "DataTypeGraphInfo"
        description that holds the reference.  Set only in a type graph description; see
        @ref DataProvider::AbstractDataProviderType::getInfoGraph() "AbstractDataProviderType::getInfoGraph()"

        @since DataProvider 3.11
    */
    *string type_ref;

    #! The type table that the references in this description refer to, if this is the root of such a description
    /** A description of a type of a type graph can travel without its graph description: a data provider index stores
        the option types of an app as references into one type table of the app, and its readers give the table to
        each option type description that refers to it, so that
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()" restores the type from
        the description alone

        @since DataProvider 3.11
    */
    *hash<string, hash<DataTypeInfo>> type_graph;

    #! @ref True if this description is shortened: it does not say what the type is made of; not set otherwise
    /** The answer of @ref DataProvider::DpqlActionSession "DpqlActionSession" to \c dpql-set-context describes the type
        of a field in this way if the type needs too many type descriptions; see
        @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()".  So does
        @ref DataProvider::DataProvider::getInfoAsData() "DataProvider::getInfoAsData()" with type information for the
        types of options, expressions, events and messages.  The description gives the type's name, texts, base type,
        requiredness, accepted and returned types, tags, and path, if it has one.  It gives no fields, element type,
        alternatives of a union, type of other fields, allowed values, options, default value or constraints, so a
        type without \c fields here can have fields.

        The complete type cannot be made from such a description, unless it has the path of a type that is registered
        in the process:
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()" refuses it otherwise.
        Code that has the type object describes the complete type with
        @ref DataProvider::AbstractDataProviderType::getInfoGraph() "AbstractDataProviderType::getInfoGraph()"
    */
    *bool shortened;
}

#! A type graph description, in which each type with fields and each union type is described once
/** Each type with fields and each union type that the described type refers to, directly or through other types, is
    described once in \c types under a key, and every reference to it, including a recursive one, is a description with
    that key in @ref DataProvider::DataTypeInfo::type_ref "type_ref"; other types are described in place.  The size of
    the description is therefore proportional to the number of distinct types and fields, while the complete
    description of @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()"
    describes a type again at every path to it, which is exponential in the size of a graph whose types refer to each
    other.

    @see @ref DataProvider::AbstractDataProviderType::getInfoGraph() "AbstractDataProviderType::getInfoGraph()",
    @ref DataProvider::DataTypeGraphBuilder "DataTypeGraphBuilder", and
    @ref DataProvider::AbstractDataProviderType::getFromGraph() "AbstractDataProviderType::getFromGraph()"

    @since DataProvider 3.11
*/
public hashdecl DataTypeGraphInfo {
    #! The description of the type; a reference if it is a type with fields or a union type
    hash<DataTypeInfo> type;

    #! The descriptions of the types with fields and the union types of the graph, by key
    /** Keys are \c "1", \c "2", ... in the order in which the types are first referred to
    */
    hash<string, hash<DataTypeInfo>> types;
}

#! Validation constraints of a data type
/** These are the validation keywords of JSON Schema, which describe constraints on values beyond their type.  Each
    constraint applies only to values of the kind it describes (for example, \c min_length only to strings), so a
    constraint on a type that accepts values of several kinds applies to the values it describes.  The constraints of
    a type are enforced by
    @ref AbstractDataProviderType::checkConstraints() "AbstractDataProviderType::checkConstraints()" for the types
    provided by this module, and are part of the type's description, so that a type restored from its description
    with @ref AbstractDataProviderType::get() "AbstractDataProviderType::get()" enforces them too.

    The \c minimum, \c maximum, \c exclusive_minimum and \c exclusive_maximum comparisons use all decimal
    digits needed to recover a float, both for the value and for the limit. The same applies to numbers
    indistinguishable from widened floats. For example, the float sum \c 0.1 + \c 0.2 is 0.30000000000000004
    and exceeds a maximum of 0.3. Only \c multiple_of allows for accumulated float rounding error.

    @since DataProvider 3.8
*/
public hashdecl DataTypeConstraintInfo {
    #! The smallest number accepted
    *softnumber minimum;

    #! The largest number accepted
    *softnumber maximum;

    #! Numbers must be greater than this value
    *softnumber exclusive_minimum;

    #! Numbers must be less than this value
    *softnumber exclusive_maximum;

    #! Numbers must be a multiple of this value
    /** For floats and numbers indistinguishable from widened floats, the quotient may differ from
        an integer by up to 1e-12 of the quotient's magnitude, capped at one millionth of a step (1e-6).
        Whole operands are checked exactly.
    */
    *softnumber multiple_of;

    #! The minimum number of characters in a string
    *int min_length;

    #! The maximum number of characters in a string
    *int max_length;

    #! A regular expression that strings must match somewhere; it is not implicitly anchored
    *string pattern;

    #! The minimum number of elements in a list
    *int min_items;

    #! The maximum number of elements in a list
    *int max_items;

    #! Whether the elements of a list must all be different
    *bool unique_items;

    #! The minimum number of keys in a hash
    *int min_properties;

    #! The maximum number of keys in a hash
    *int max_properties;

    #! The values accepted, compared as strings
    *list<string> enum_values;

    #! For union types: whether values must match exactly one alternative instead of at least one
    *bool exclusive_union;

    #! For union types: the name of the hash key whose value selects the alternative
    *string discriminator;

    #! For union types with a discriminator: maps values of the discriminator key to alternative indexes
    *hash<string, int> discriminator_mapping;
}

/** @defgroup data_type_tags Data Type Tag Constants
    These constants provide predefined data type tags
*/
#/@{
#! Tag indicating that a string value can be taken from a file
public const string DTT_FromFile = "from_file";

#! Tag indicates that a string value can indicate a location
public const string DTT_FromLocation = "from_location";

#! Tag indicates that the value is only applicable in client contexts
public const string DTT_ClientOnly = "client_only";
#/@}

#! describes a data type
public class AbstractDataProviderType inherits Qore::Serializable {
    public {
        static Type nothingType = Reflection::NothingType;
        static Type anyType = Reflection::AutoType;
        #! The "any" data type (accepts any value); lazily constructed on first access
        /** A static class variable rather than a constant because it is an instance of a subclass
            (QoreDataType) of the enclosing class: Qore initializes static variable values lazily on first
            access (not at class-init time), so this does not form a class-initialization cycle even though
            AbstractDataProviderType's own static initializer references a subclass. */
        static AbstractDataProviderType anyDataType = new QoreDataType(AutoType);

        #! Default description
        const string DefaultDesc = "no description available";

        #! The members of the type description returned by getConfigInfo()
        /** @since DataProvider 3.11
        */
        const list<string> ConfigInfoKeys = ("name", "path", "base_type", "options", "default_value", "mandatory",
            "tags", "default_field_type_info");
    }

    private:internal {
        #! True if the tenant of an isolation domain owns the type: it was created for code that the sandbox of an isolation domain governs
        /** Such a type is not a shared object and cannot be frozen; only its tenant changes it (qore#8966); set by the
            constructor and by copy(); see checkChange(), freeze() and DataProviderSandboxState::takeForCallerTenant()
        */
        transient bool tenant_owned = False;

        #! The build that created the type, if only that build changes it
        /** Set by the constructor and by copy(); see checkChange() and
            DataProviderSandboxState::runImmutableTypeBuild()
        */
        transient *int immutable_build;
    }

    private {
        #! type options
        hash<auto> options;

        #! True if the type was created by code that is not restricted and that no isolation domain governs, such as the initialization of a module
        /** Such a type can be shared by every Program of the process (in a constant or a static variable of a
            module), so sandboxed code cannot change it (qore#6843); see checkChange().  A type that the tenant of an
            isolation domain owns is not shared (see \c tenant_owned)
        */
        transient bool shared_object = SandboxManager::createsSharedObjects();

        #! True once freeze() has marked the type as shared; see freeze()
        transient bool frozen;

        #! type tags
        *hash<auto> tags;

        #! The type path, if any
        *string path;

        #! Validation constraints, if any
        *hash<DataTypeConstraintInfo> constraints;

        #! Decimal comparison bounds, rebuilt on first use after deserialization
        transient *hash<string, number> decimal_limits;

        #! Enum lookup sets (exact strings and canonical numeric keys), rebuilt on first use after deserialization
        transient *hash<auto> enum_cache;

        #! The compiled pattern of the constraints (\c src: the pattern, \c re: its Regex), if any (qore#6603)
        transient *hash<auto> pattern_cache;

        #! The identity of the schema the type was built from, if any; see getSchemaIdentity()
        *string schema_identity;
    }

    #! creates the type
    constructor() {
        initTenantOwnership();
    }

    #! creates the type
    constructor(string path) {
        initTenantOwnership();
        self.path = path;
    }

    #! creates the type and sets options
    /** @param options a hash of options, if any options match supported options for this type, they are set
        @param tags any user-defined tags to set on the type
        @param path the registered type path, if any

        @throw TYPE-OPTION-ERROR option value has an invalid type
    */
    constructor(hash<auto> options, *hash<auto> tags, *string path) {
        initTenantOwnership();
        setOptions(options);
        if (tags) {
            self.tags = tags;
        }
        if (path.val()) {
            self.path = path;
        }
    }

    #! creates the type and sets options
    /** @param options a hash of options, if any options match supported options for this type, they are set
        @param tags any user-defined tags to set on the type
        @param path the registered type path, if any

        @throw TYPE-OPTION-ERROR option value has an invalid type
    */
    constructor(*hash<auto> options, hash<auto> tags, *string path) {
        initTenantOwnership();
        if (options) {
            setOptions(options);
        }
        if (tags) {
            self.tags = tags;
        }
        if (path.val()) {
            self.path = path;
        }
    }

    #! Returns the validation constraints of the type, if any
    /** @return the validation constraints of the type, if any

        @since DataProvider 3.8
    */
    *hash<DataTypeConstraintInfo> getConstraints() {
        return constraints;
    }

    #! Returns a copy of the type with the given validation constraints
    /** Types are commonly shared, so constraints are only ever set on a copy

        @param constraints the validation constraints of the copy; if empty, the copy has no constraints

        @return a copy of the type with the given validation constraints, or the type itself if neither it nor the
        copy has any constraints

        @since DataProvider 3.8
    */
    AbstractDataProviderType copyWithConstraints(*hash<DataTypeConstraintInfo> constraints) {
        if (!constraints && !self.constraints) {
            return self;
        }
        # a pattern is compiled here, so that one that is not valid is an error of the type and not of each value
        # (qore#6603)
        *hash<auto> pc;
        if (constraints.pattern.val()) {
            Regex re(constraints.pattern);
            pc = {"src": constraints.pattern, "re": re};
        }
        AbstractDataProviderType rv = self.copy();
        # an empty constraints hash means no constraints
        rv.setTypeConstraints(constraints ?: NOTHING);
        rv.pattern_cache = pc;
        return rv;
    }

    #! Returns the compiled regular expression of a pattern, compiled once for each pattern string (qore#6603)
    /** The cache is not serialized; a deserialized object compiles the pattern on first use

        @throw REGEX-COMPILATION-ERROR the pattern is not a valid regular expression
    */
    private:internal Regex getPatternRegex(string pattern) {
        *hash<auto> pc = pattern_cache;
        if (pc.src === pattern) {
            return pc.re;
        }
        Regex re(pattern);
        # a type that is a shared object caches what it compiles from itself in an update scope (qore#6843)
        if (SandboxManager::isSharedObject(self)) {
            # the Regex is shared with the type: a registry that publishes the type refuses one that reaches an
            # object that is not frozen (qore#8992); the code of the type's class may share objects in its update
            # scope
            SandboxManager::updateSharedObject(self, sub () {
                SandboxManager::shareObject(re, False);
                pattern_cache = {"src": pattern, "re": re};
            });
        } else {
            Priv::write_unshared_cache(self, sub () { pattern_cache = {"src": pattern, "re": re}; });
        }
        return re;
    }

    #! Returns the error code for reporting an error raised when a part of a value, such as a field, was checked
    /** A value that a type refuses is reported with \c TYPE-VALUE-ERROR.  A type never refuses a value with one of
        the %Qore language errors (a type error in the code, a call that no variant accepts, or an exhausted stack),
        with an error that ends the thread's work (see @ref isCheckEnded()), nor with
        \c SCHEMA-DOCUMENT-DESTROYED, which a schema type raises when the document it needs to check the value no
        longer exists, or with \c SCHEMA-CHECK-LIMIT-ERROR (see @ref dataprovider_check_limit): they mean that the check
        itself failed, so they keep their code, to be told apart from a value that was refused.

        @param err the code of the error raised when the part of the value was checked

        @return the error code to report: \a err if it is a language error, an error that ends the
        thread's work, \c SCHEMA-DOCUMENT-DESTROYED or \c SCHEMA-CHECK-LIMIT-ERROR, otherwise \c TYPE-VALUE-ERROR

        @since DataProvider 3.11
    */
    static string getValueErrorCode(string err) {
        switch (err) {
            case "RUNTIME-TYPE-ERROR":
            case "RUNTIME-OVERLOAD-ERROR":
            # a schema whose document has been destroyed cannot check the value (see the OpenApi3 and Swagger
            # modules); this is a condition of the lifetime of the type, not a refused value
            case "SCHEMA-DOCUMENT-DESTROYED":
            # the check was ended before it was known if the value is valid; see ValueCheckBudget
            case "SCHEMA-CHECK-LIMIT-ERROR":
                return err;
        }
        # the check was ended with the work of its thread; it did not refuse the value (qore#7734)
        return AbstractDataProviderType::isCheckEnded(err) ? err : "TYPE-VALUE-ERROR";
    }

    #! Returns True if an error means that the work of the thread was ended while a value was checked
    /** The stack was exhausted, the thread was cancelled, its Program was interrupted, or a limit of a sandbox was
        reached.  Such an error says nothing about the value, so it is never taken as a refusal.

        @param err the code of the error raised when the value was checked

        @return True if the check was ended

        @since DataProvider 3.49
    */
    static bool isCheckEnded(string err) {
        switch (err) {
            case "STACK-LIMIT-EXCEEDED":
            case "THREAD-CANCELLED":
            case "PROGRAM-INTERRUPTED":
            case "SANDBOX-TIMEOUT":
            case "SANDBOX-MEMORY-LIMIT":
                return True;
        }
        return False;
    }

    #! Returns the error code for reporting an error raised when a part of a value that may be missing was checked
    /** Like getValueErrorCode(), but a part that was refused because it is missing is reported with
        \c MISSING-VALUE-ERROR; an error that means that the check itself failed keeps its code whether or not the
        part has a value.

        @param err the code of the error raised when the part of the value was checked
        @param has_value whether the part of the value exists

        @return the error code to report: \a err if getValueErrorCode() keeps it, otherwise \c TYPE-VALUE-ERROR for
        a part with a value and \c MISSING-VALUE-ERROR for a missing part

        @since DataProvider 3.11
    */
    static string getRefusalErrorCode(string err, bool has_value) {
        string code = getValueErrorCode(err);
        if (code != "TYPE-VALUE-ERROR") {
            return code;
        }
        return has_value ? code : "MISSING-VALUE-ERROR";
    }

    #! Returns True if an error raised when one alternative of a union checked a value means that the check failed
    /** A union tries its alternatives in turn, and an alternative that refuses the value does not match it.  An
        error that means that the check itself failed (a call that no variant accepts, an exhausted stack, a cancelled
        or interrupted thread or a schema whose document no longer exists) must be raised instead of trying the next
        alternative.  \c RUNTIME-TYPE-ERROR is not one of them here, as a type from outside this module may still refuse
        a value with it.

        @param err the code of the error raised by the alternative

        @return True if the error must be raised instead of trying the next alternative

        @since DataProvider 3.11
    */
    static bool isAlternativeCheckFailure(string err) {
        return err != "RUNTIME-TYPE-ERROR" && getValueErrorCode(err) != "TYPE-VALUE-ERROR";
    }

    #! Checks the given value against the validation constraints of the type
    /** @param value the value to check; values of kinds that no constraint describes are not checked

        @throw TYPE-VALUE-ERROR the value violates a constraint

        @since DataProvider 3.8
    */
    checkConstraints(auto value) {
        if (!constraints) {
            return;
        }
        if (constraints.enum_values && exists value) {
            checkEnumConstraint(value);
        }
        switch (value.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                checkNumericConstraints(value);
                break;
            case NT_STRING:
                if (exists constraints.min_length && value.length() < constraints.min_length) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y requires at least %d character%s; got %d",
                        getName(), constraints.min_length, constraints.min_length == 1 ? "" : "s", value.length());
                }
                if (exists constraints.max_length && value.length() > constraints.max_length) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y accepts at most %d character%s; got %d",
                        getName(), constraints.max_length, constraints.max_length == 1 ? "" : "s", value.length());
                }
                if (constraints.pattern.val() && !getPatternRegex(constraints.pattern).match(value)) {
                    throw "TYPE-VALUE-ERROR", sprintf("value %y does not match the pattern %y of type %y", value,
                        constraints.pattern, getName());
                }
                break;
            case NT_LIST:
                if (exists constraints.min_items && value.size() < constraints.min_items) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y requires at least %d element%s; got %d", getName(),
                        constraints.min_items, constraints.min_items == 1 ? "" : "s", value.size());
                }
                if (exists constraints.max_items && value.size() > constraints.max_items) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y accepts at most %d element%s; got %d", getName(),
                        constraints.max_items, constraints.max_items == 1 ? "" : "s", value.size());
                }
                if (constraints.unique_items) {
                    hash<string, bool> seen;
                    foreach auto element in (value) {
                        int etc = element.typeCode();
                        string key = (etc == NT_INT || etc == NT_FLOAT || etc == NT_NUMBER)
                            ? "num:" + (getNumericEnumKey(element) ?? sprintf("%y", element))
                            : sprintf("%s:%y", element.type(), element);
                        if (seen{key}) {
                            throw "TYPE-VALUE-ERROR", sprintf("type %y requires unique elements; %s is repeated",
                                getName(), formatConstraintValue(element));
                        }
                        seen{key} = True;
                    }
                }
                break;
            case NT_HASH:
                if (exists constraints.min_properties && value.size() < constraints.min_properties) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y requires at least %d key%s; got %d", getName(),
                        constraints.min_properties, constraints.min_properties == 1 ? "" : "s", value.size());
                }
                if (exists constraints.max_properties && value.size() > constraints.max_properties) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y accepts at most %d key%s; got %d", getName(),
                        constraints.max_properties, constraints.max_properties == 1 ? "" : "s", value.size());
                }
                break;
        }
    }

    # Keep the original bounds for getConstraints(), descriptions and serialization.
    private setTypeConstraints(*hash<DataTypeConstraintInfo> data) {
        constraints = data;
        decimal_limits = makeDecimalLimits(data);
        enum_cache = makeEnumCache(data);
    }

    private:internal {
        #! Magnitude limits for plain decimal enum keys; beyond this scientific notation keeps keys bounded
        const EnumKeyHugeNumber = 1e400n;
        const EnumKeyTinyNumber = 1e-400n;
    }

    #! Returns the canonical decimal key for a numeric value, comparing all digits without 9-digit float truncation
    /** Integers, floats, and arbitrary-precision numbers with the same decimal value map to the same key
        (for example, @c 1, @c 1.0, and @c 1n all map to @c "1", @c -0.0 maps to @c "0", and
        @c 1.23456789012 maps to @c "1.23456789012").  @c NaN and non-numeric values return @ref nothing.

        @param value the value to canonicalize

        @return the canonical decimal string, or @ref nothing for @c NaN or non-numeric values

        @since DataProvider 3.78
    */
    static *string getNumericEnumKey(auto value) {
        switch (Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode()) {
            case NT_INT:
                return value.toString();
            case NT_FLOAT:
            case NT_NUMBER: {
                if (value.nanp() || value.infp()) {
                    return NOTHING;
                }
                number n = decimalOperand(value);
                if (!n) {
                    return "0";
                }
                number a = abs(n);
                return (a >= EnumKeyHugeNumber || a < EnumKeyTinyNumber)
                    ? n.toStringRoundTrip(True)
                    : n.toStringRoundTrip();
            }
        }
    }

    #! Returns the canonical lookup key for a scalar enum or allowed value
    /** Strings are returned verbatim so distinct texts such as @c "01", @c "1.0", and @c "1" never collide;
        numeric values use @ref getNumericEnumKey(); other stringifiable scalar values use @c toString().

        @param value the scalar value to key

        @return the canonical key string, or @ref nothing for @ref nothing, @c NaN, or non-stringifiable values

        @since DataProvider 3.78
    */
    static *string getEnumValueKey(auto value) {
        if (!exists value || Qore::type(value) == Type::Object) {
            return NOTHING;
        }
        switch (value.typeCode()) {
            case NT_STRING:
                return value;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return getNumericEnumKey(value);
        }
        return value.strp() ? value.toString() : NOTHING;
    }

    #! Formats a value for constraint error messages without truncating high-precision floats or numbers
    /** @param value the value to format

        @return a string representation preserving full precision for finite floats and numbers

        @since DataProvider 3.78
    */
    static string formatConstraintValue(auto value) {
        int tc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        if (tc == NT_FLOAT || tc == NT_NUMBER) {
            return getNumericEnumKey(value) ?? sprintf("%y", value);
        }
        if (tc == NT_INT) {
            return value.toString();
        }
        if (tc == NT_LIST) {
            return "[" + (map formatConstraintValue($1), value).join(", ") + "]";
        }
        if (tc == NT_HASH) {
            return "{" + (map sprintf("%y: %s", $1.key, formatConstraintValue($1.value)),
                value.pairIterator()).join(", ") + "}";
        }
        return sprintf("%y", value);
    }

    private static hash<auto> makeEnumCache(*hash<DataTypeConstraintInfo> data) {
        if (!data.enum_values) {
            return {};
        }
        hash<string, bool> strings = {};
        hash<string, bool> numbers = {};
        bool has_nul = False;
        foreach string s in (data.enum_values) {
            if (s.contains(chr(0))) {
                has_nul = True;
            } else {
                strings{s} = True;
            }
            if (s =~ /^[+-]?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?\z/) {
                try {
                    number n = number(s);
                    # Reject overflow to INF or underflow of a non-zero literal to 0
                    if (!n.infp() && !n.nanp()
                            && (n || s =~ /^[+-]?0(?:\.0+)?(?:[eE][+-]?[0-9]+)?\z/)) {
                        *string nk = getNumericEnumKey(n);
                        if (exists nk) {
                            numbers{nk} = True;
                        }
                    }
                } catch () {
                    # ignore unparseable out-of-range exponents
                }
            }
        }
        return {
            "strings": strings,
            "numbers": numbers,
            "has_nul": has_nul,
        };
    }

    #! Checks type constraints using the pre-widening numeric or wire-string input when applicable
    private checkConstraintsForInput(auto orig, auto value, *string number_format) {
        if (!constraints) {
            return;
        }
        int otc = Qore::type(orig) == Type::Object ? NT_OBJECT : orig.typeCode();
        int vtc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        if (otc == NT_STRING && (vtc == NT_DATE || vtc == NT_BINARY)) {
            checkConstraints(orig);
            return;
        }
        checkConstraints(DataProviderAllowedValueKeys::getCheckValue(orig, value, number_format));
    }

    #! Checks a value against the accepted values; a list, a hash and an accepted @ref null are not checked
    private:internal checkEnumConstraint(auto value) {
        int tc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        if (tc == NT_LIST || tc == NT_HASH
                || (tc == NT_NULL && (isOrNothingType() || getAcceptTypeHash()."null"))) {
            return;
        }
        *hash<auto> cache = enum_cache;
        if (!exists cache) {
            cache = makeEnumCache(constraints);
            if (SandboxManager::isSharedObject(self)) {
                SandboxManager::updateSharedObject(self, sub () { enum_cache = cache; });
            } else {
                Priv::write_unshared_cache(self, sub () { enum_cache = cache; });
            }
        }
        if (tc == NT_NULL) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept value %y; accepted values: %s", getName(),
                value, formatConstraintValue(constraints.enum_values));
        }
        if (tc == NT_INT || tc == NT_FLOAT || tc == NT_NUMBER) {
            *string num_key = getNumericEnumKey(value);
            if (!exists num_key || !cache.numbers{num_key}) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept value %s; accepted values: %s", getName(),
                    formatConstraintValue(value), formatConstraintValue(constraints.enum_values));
            }
            return;
        }
        string str = value.toString();
        bool ok = (cache.has_nul || str.contains(chr(0)))
            ? inlist(str, constraints.enum_values)
            : (cache.strings{str} ?? False);
        if (!ok) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept value %s; accepted values: %s", getName(),
                formatConstraintValue(value), formatConstraintValue(constraints.enum_values));
        }
    }

    private static hash<string, number> makeDecimalLimits(*hash<DataTypeConstraintInfo> data) {
        # An empty hash marks a type without bounds. NOTHING means the transient member was not restored.
        hash<string, number> limits = {};
        foreach string key in (("minimum", "maximum", "exclusive_minimum", "exclusive_maximum")) {
            if (exists data{key}) {
                limits{key} = decimalOperand(data{key});
            }
        }
        return limits;
    }

    #! Checks a numeric value against the numeric constraints of the type
    private checkNumericConstraints(auto value) {
        *hash<string, number> limits = decimal_limits;
        if (!exists limits) {
            # Publish the complete bounds in the same update scope as the compiled pattern.
            limits = makeDecimalLimits(constraints);
            if (SandboxManager::isSharedObject(self)) {
                SandboxManager::updateSharedObject(self, sub () { decimal_limits = limits; });
            } else {
                Priv::write_unshared_cache(self, sub () { decimal_limits = limits; });
            }
        }
        if (limits) {
            number n = decimalOperand(value);
            if (n.nanp() || n.infp()) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a finite numeric value; got %s", getName(),
                    formatConstraintValue(value));
            }
            if (exists limits.minimum && n < limits.minimum) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a value of at least %s; got %s", getName(),
                    formatConstraintValue(constraints.minimum), formatConstraintValue(n));
            }
            if (exists limits.maximum && n > limits.maximum) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a value of at most %s; got %s", getName(),
                    formatConstraintValue(constraints.maximum), formatConstraintValue(n));
            }
            if (exists limits.exclusive_minimum && n <= limits.exclusive_minimum) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a value greater than %s; got %s", getName(),
                    formatConstraintValue(constraints.exclusive_minimum), formatConstraintValue(n));
            }
            if (exists limits.exclusive_maximum && n >= limits.exclusive_maximum) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a value less than %s; got %s", getName(),
                    formatConstraintValue(constraints.exclusive_maximum), formatConstraintValue(n));
            }
        }
        if (constraints.multiple_of && !isMultipleOf(value, constraints.multiple_of, True)) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y requires a multiple of %s; got %s", getName(),
                formatConstraintValue(constraints.multiple_of), formatConstraintValue(decimalOperand(value)));
        }
    }

    #! Returns whether a finite numeric value is a multiple of a finite, nonzero divisor
    /** Missing operands and a zero divisor return False. The sign of either operand is immaterial.
        An operand too large for its precision to distinguish consecutive integers also returns False.

        Set \a allow_float_error to True to apply the same bounded rounding allowance for calculated
        floats as the \c multiple_of data type constraint. The default is False.

        @since DataProvider 3.71
    */
    static bool isMultipleOf(auto value, auto divisor, bool allow_float_error = False) {
        if (!inlist(value.typeCode(), (NT_INT, NT_FLOAT, NT_NUMBER))
                || !inlist(divisor.typeCode(), (NT_INT, NT_FLOAT, NT_NUMBER))) {
            return False;
        }
        number n = abs(decimalOperand(value));
        number d = abs(decimalOperand(divisor));
        if (!d || n.nanp() || d.nanp() || n.infp() || d.infp()) {
            return False;
        }
        # At 2^p a p-bit number can no longer distinguish adjacent integers. Reject either
        # operand there and above, since a rounded input can look like an exact multiple.
        if (n >= exp2(number(n.prec())) || d >= exp2(number(d.prec()))) {
            return False;
        }
        if (!n) {
            return True;
        }
        if (round(n) == n && round(d) == d) {
            if (n < 9223372036854775808n && d < 9223372036854775808n) {
                return !(n.toInt() % d.toInt());
            }
            # % narrows to int64. Binary long division keeps the remainder exact: each subtraction
            # is between numbers within a factor of two, and scaling by powers of two is exact.
            if (n < d) {
                return False;
            }
            number step = d;
            number half = n / 2n;
            while (step <= half) {
                step *= 2n;
            }
            while (step >= d) {
                if (n >= step) {
                    n -= step;
                    if (!n) {
                        return True;
                    }
                }
                step /= 2n;
            }
            return False;
        }
        number q = n / d;
        # Sums of many float amounts accumulate more than a single rounding error.
        # The optional allowance never exceeds a millionth of a step.
        if (allow_float_error && isFloatOperand(value, number(value))) {
            return !q.infp() && q && abs(q - round(q)) <= min(q * 0.000000000001n, 0.000001n);
        }
        # MPFR rounds each input and the division to within 2^-p relative error at p bits.
        # Allow four such errors at the least precision (at least 128 bits for decimal inputs).
        # Cap the absolute error so a large quotient never admits an appreciable fractional part.
        number tolerance = q * exp2(number(2 - min(n.prec(), d.prec(), q.prec())));
        return !q.infp() && q && abs(q - round(q)) <= min(tolerance, 0.000000000001n);
    }

    # A softnumber can already have been widened from a float. Use the same printed decimal
    # as for a direct float, without converting arbitrary-precision inputs through double.
    private static bool isFloatOperand(auto value, number n) {
        return value.typeCode() == NT_FLOAT || (n != round(n) && number(n.toFloat()) == n);
    }

    private static number decimalOperand(auto value) {
        number n = number(value);
        if (isFloatOperand(value, n)) {
            return number(n.toFloat().toStringRoundTrip());
        }
        return n;
    }

    #! Copy and set new tags to the copy
    AbstractDataProviderType copyWithTags(*hash<auto> new_tags) {
        AbstractDataProviderType t = self.copy();
        t.tags = new_tags;
        return t;
    }

    #! Returns the description
    string getDesc() {
        return DefaultDesc;
    }

    #! Returns the type path in the type cache, if any
    /** @since DataProvider 3.0
    */
    *string getPath() {
        return path;
    }

    #! Sets the type path for the type
    /** @since DataProvider 3.0
    */
    setPath(string path) {
        checkChange("options");
        self.path = path;
    }

    #! Clears the type path for the type
    /** @since DataProvider 3.0
    */
    clearPath() {
        checkChange("options");
        remove path;
    }

    #! Returns the identity of the schema the type was built from, if any
    /** A producer that builds types from a schema, such as a REST schema, gives each type the identity of the
        schema it stands for (for a REST schema, the location of the schema in its document).  Two types with the
        same name and fields built from different schemas, which can describe their fields differently, can then
        be told apart: the identity is part of the type's presentation identity
        (@ref DataProvider::DataProviderPresentation::typePresentationIdentity() "DataProviderPresentation::typePresentationIdentity()"), so that each schema has its own catalog
        messages.  The identity is technical; it never depends on a description or other presentation text.

        Copies of the type, such as its "or nothing" type, have the same identity.

        @return the identity of the schema the type was built from, or @ref nothing if the producer gave none

        @see setSchemaIdentity()

        @since DataProvider 3.11
    */
    *string getSchemaIdentity() {
        return schema_identity;
    }

    #! Sets the identity of the schema the type was built from
    /** Only the producer of a type sets it, before the type is published; see getSchemaIdentity()

        @param schema_identity the technical identity of the schema the type was built from, or @ref nothing to
        clear it

        @since DataProvider 3.11
    */
    setSchemaIdentity(*string schema_identity) {
        checkChange("options");
        self.schema_identity = schema_identity;
    }

    #! Returns supported options
    *hash<string, hash<DataProviderTypeOptionInfo>> getSupportedOptions() {
        # this method intentionally left blank
    }

    #! Returns a description of the type as an input type
    /** @return a description of the type as an input type; only the following keys are returned
        - \c name
        - \c types_returned
        - \c fields
        - \c base_type

        @throw DATA-TYPE-INFO-ERROR the types that the type refers to refer to each other in too many ways to be
        described as a tree; see getInfo()

        @note A type whose example needs too many values is described without an example; see getExampleValue()

        @since DataProvider 3.49 the number of values made for the examples in one description has a limit
        @since DataProvider 3.64 the number of type descriptions made for one description has a limit
    */
    hash<DataTypeInfo> getInputInfo(*bool simple) {
        # the examples of all fields in the description have one count
        bool first_example = Priv::open_examples();
        on_exit if (first_example) {
            # a type described after the examples ran out can lack its example: the next alternative of a union, which
            # has a count of its own, describes it again
            if (Priv::exmade >= Priv::MaxDescriptionExampleValues) {
                remove imap;
            }
            remove Priv::exmade;
        }
        # the types described for the description have one count, and their descriptions are kept until it ends
        bool first_part = Priv::open_type_parts(self);
        on_exit if (first_part) {
            remove Priv::iroot;
            remove imap;
            remove itrunc;
            remove union_results;
        }
        # a hashdecl that refers to itself has a new type object at each reference
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        # to catch recursive fields
        string uh = Priv::get_described_identity(self);
        # a truncated description has the key of the description that it stands for, so that it is restored as that type
        *string unique_key = rimap{uh};
        bool recursive = exists unique_key;
        if (!recursive) {
            unique_key = rimap{uh} = get_object_unique_hash(self);
        }
        on_exit if (!recursive) {
            remove rimap{uh};
        }
        Priv::count_type_part();
        return <DataTypeInfo>{
            "name": getName(),
            "types_returned": keys getReturnTypeHash(simple),
            "fields": !recursive ? getFieldInfo() : NOTHING,
            "recursive": recursive,
            "unique_key": unique_key,
            "base_type": getBaseTypeName(),
        };
    }

    #! Returns a description of the type as a hash
    /** @param simple if @ref True, return simplified type names in \c types_accepted and \c types_returned

        @return a description of the type

        @note
        - A type whose example needs too many values is described without an example; see getExampleValue().  The
          examples of each alternative of a union that is described itself have a limit of their own: if the examples of
          one alternative run out, its types, fields and names are complete, and the next alternative has examples
        - A type that several alternatives of a union refer to is described once for all of them, and equal types of a
          @ref hashdecl "hashdecl" have the same \c unique_key in all alternatives
        - A type that refers to itself, directly or through other types, is described with its fields once on each path;
          below that, its description has \c recursive set to @ref True and the \c unique_key of the description that it
          stands for.  The types of the members of @ref hashdecl "hashdecls" are recognized by the hashdecl, so
          <tt>hash&lt;Node&gt;</tt> and <tt>*hash&lt;Node&gt;</tt> are described once each
          if \c Node has a member of the type <tt>*hash&lt;Node&gt;</tt>

        - Types that refer to each other are described again on each path to them, so the number of type descriptions to
          be made can grow exponentially with the number of such types, as in a large REST schema whose records refer
          to each other.  At most 10000 are made for one description; a type that needs more, also one with that many
          types that do not refer to each other, is described with getInfoGraph()

        @throw DATA-TYPE-INFO-ERROR the description needs more than 10000 type descriptions

        @see getInfoGraph() for a description in which each type is described once and that has no such limit

        @since DataProvider 3.49 the number of values made for the examples in one description has a limit
        @since DataProvider 3.64 a type of a hashdecl that refers to itself can be described
        @since DataProvider 3.64 the number of type descriptions made for one description has a limit
        @since DataProvider 3.75 the alternatives of a union share the descriptions of their types
    */
    hash<DataTypeInfo> getInfo(*bool simple) {
        # the examples of all fields in the description have one count
        bool first_example = Priv::open_examples();
        on_exit if (first_example) {
            # a type described after the examples ran out can lack its example: the next alternative of a union, which
            # has a count of its own, describes it again
            if (Priv::exmade >= Priv::MaxDescriptionExampleValues) {
                remove imap;
            }
            remove Priv::exmade;
        }
        # the types described for the description have one count, and their descriptions are kept until it ends
        bool first_part = Priv::open_type_parts(self);
        on_exit if (first_part) {
            remove Priv::iroot;
            remove imap;
            remove itrunc;
            remove union_results;
        }
        # a hashdecl that refers to itself has a new type object at each reference
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        # to catch recursive fields
        string uh = Priv::get_described_identity(self);

        # while a type graph is described (see DataTypeGraphBuilder), a type with fields or a union type below the
        # type being described is a reference to its description in the graph
        if (tgraph) {
            if (tgraph.build == uh) {
                remove tgraph.build;
            } else if (getFields() || (self instanceof QoreUnionDataType)) {
                return type_graph_reference(self, uh, simple);
            }
        }

        # "rimap" only tracks types on the current path, so a type object reachable by more than one path (i.e. any
        # shared subtype in a type DAG) would be re-expanded at every occurrence, which is exponential in the depth
        # of the graph.  Memoize each type's info for the duration of the outermost call instead, so also for all
        # alternatives of a union; results are shared by reference, so this bounds both the time and the memory by the
        # number of distinct type objects
        string ck = uh + (simple ? "-s" : "-f");
        if (*hash<DataTypeInfo> cached = imap{ck}) {
            return cached;
        }
        Priv::count_type_part();

        # a truncated description has the key of the description that it stands for, so that it is restored as that type
        *string unique_key = rimap{uh};
        bool recursive = exists unique_key;
        if (!recursive) {
            unique_key = rimap{uh} = get_object_unique_hash(self);
        }
        on_exit if (!recursive) {
            remove rimap{uh};
        }
        on_error rethrow $1.err, Priv::get_read_error_desc($1, "type", getName(),
            sprintf("%s recursive: %y rimap: %y", uh, recursive, rimap.size()));

        # info for a type truncated by a cycle depends on the path taken to reach it, so it cannot be memoized;
        # record truncations so that every type on the cycle's path is excluded from the cache as well
        int trunc0 = itrunc ?? 0;
        if (recursive) {
            itrunc = trunc0 + 1;
        }
        hash<DataTypeInfo> rv = <DataTypeInfo>{
            "name": getName(),
            "display_name": getDisplayName(),
            "short_desc": getShortDescription(),
            "desc": getDesc(),
            "supported_options": getSupportedOptions(),
            "options": getOptionInfo(),
            "base_type": getBaseTypeName(),
            # NOTE: asked through isMandatory() rather than by looking for NT_NOTHING in the direct type
            # hash; that hash reports the base type code of the type's value, so an "or nothing" type
            # contributes only its value's code and would be reported as mandatory here
            "mandatory": isMandatory(),
            "types_accepted": keys getAcceptTypeHash(simple),
            "types_returned": keys getReturnTypeHash(simple),
            "fields": !recursive ? getFieldInfo() : NOTHING,
            "recursive": recursive,
            # in a type graph description, a type is identified by its key; a type described in place has none
            "unique_key": tgraph ? tgraph.key_map{uh} ?? "" : unique_key,
            "tags": tags,
            "constraints": constraints,
        };
        # element types are traversed as live objects, so a cyclic element-type graph would recurse without
        # bound here; suppress it on the same condition as "fields", with "recursive" marking the truncation
        if (!recursive) {
            if (*AbstractDataProviderType etype = getElementType()) {
                rv.element_type = etype.getInfo(simple);
            }
            if (*AbstractDataProviderType dftype = getDefaultFieldTypeForInfo()) {
                rv.default_field_type_info = dftype.getInfo(simple);
            }
        }
        if (exists (auto v = getDefaultValue())) {
            rv.default_value = v;
        }
        if (path.val()) {
            rv.path = path;
        }
        # only memoize path-independent results: neither this type nor anything below it was truncated by a cycle
        if (!recursive && (itrunc ?? 0) == trunc0) {
            imap{ck} = rv;
        }
        return rv;
    }

    #! Returns any default field type to describe in getInfo() while this type is on the active recursion stack
    private *AbstractDataProviderType getDefaultFieldTypeForInfo() {
        return NOTHING;
    }

    #! Returns a description of the type in which each type with fields and each union type is described once
    /** Each type with fields and each union type that the type refers to, directly or through other types, is
        described once in the \c types member under a key, and every other place refers to it with a description that
        gives the key in @ref DataProvider::DataTypeInfo::type_ref "type_ref", as an OpenAPI document describes its
        components once and refers to them with \c $ref; other types are described in place.  The descriptions of the
        types are those of getInfo(), except that the types they refer to are references.

        The description therefore grows with the number of distinct types and fields: getInfo() describes a type
        again at every path to it, which is exponential in the size of a graph whose types refer to each other, such
        as the types of a large REST schema whose records refer to each other.

        The keys are \c "1", \c "2", ... in the order in which the types are first referred to, starting with this
        type, and types and fields described in place have an empty \c unique_key, so the same type graph is always
        described identically.  To describe several types with one type table, use a
        @ref DataProvider::DataTypeGraphBuilder "DataTypeGraphBuilder".

        @param simple if @ref True, return simplified type names in \c types_accepted and \c types_returned of this
        type and of the types described with it

        @return a description of the type: \c type is its description, a reference if it is a type with fields or a
        union type, and \c types the descriptions of the types with fields and the union types by key

        @throw DATA-TYPE-GRAPH-ERROR a type graph is already being described in this thread

        @par Example:
        @code{.py}
HashDataType node("node");
node.addField(new QoreDataField("name", "the name of the node", StringType));
node.addField(new QoreDataField("children", "the child nodes", new ListDataType("list<node>", node)));
hash<DataTypeGraphInfo> graph = node.getInfoGraph();
# graph.type.type_ref == "1"; graph.types."1".fields.children.type.element_type.type_ref == "1"
AbstractDataProviderType restored = AbstractDataProviderType::getFromGraph(graph);
        @endcode

        @note A type whose example needs too many values is described without an example; see getExampleValue()

        @see getFromGraph()

        @since DataProvider 3.11
        @since DataProvider 3.49 the number of values made for the examples in one description has a limit
    */
    hash<DataTypeGraphInfo> getInfoGraph(*bool simple) {
        DataTypeGraphBuilder builder(simple);
        hash<DataTypeInfo> type = builder.add(self);
        return <DataTypeGraphInfo>{
            "type": type,
            "types": builder.getTypes(),
        };
    }

    #! Returns the description of the type that a field's configuration carries
    /** These are the members of getInfo() that describe the type itself: its name, path, base type, options, default
        value, whether it is mandatory, its tags and, for a hash type that declares no fields, the description of the
        type of its other fields.  The type's fields, element type and union members are not described, so the cost
        does not depend on the size of the type graph below the type, which a complete description of a large or
        cyclic graph makes many times higher.

        @return the members of getInfo() named in @ref ConfigInfoKeys that the type has

        @par Example
        For an order field whose hash type declares its fields, a form can read the type description without
        expanding the declared fields.
        @code{.q}
        hash<DataTypeInfo> description = order_field.getType().getConfigInfo();
        @endcode

        @since DataProvider 3.11
    */
    hash<DataTypeInfo> getConfigInfo() {
        hash<DataTypeInfo> rv = <DataTypeInfo>{
            "name": getName(),
            "options": getOptionInfo(),
            "base_type": getBaseTypeName(),
            "mandatory": isMandatory(),
            "tags": getTags(),
        };
        if (exists (auto v = getDefaultValue())) {
            rv.default_value = v;
        }
        if (path.val()) {
            rv.path = path;
        }
        # the hashdecl's default member values are not part of the description
        return rv{ConfigInfoKeys};
    }

    #! Returns the option values for a type description; objects and callable values are given by their type
    private *hash<auto> getOptionInfo() {
        if (!options) {
            return;
        }
        return map {
            $1.key: ($1.value.typeCode() == NT_OBJECT || $1.value.callp())
                ? "<" + $1.value.fullType() + ">"
                : $1.value,
        }, options.pairIterator();
    }

    #! Returns information on fields supported
    *hash<string, hash<DataFieldInfo>> getFieldInfo() {
        # an empty hash if the type has no fields
        hash<string, hash<DataFieldInfo>> rv = {};
        # a loop statement, so that a description in progress can be cancelled at each field
        foreach hash<auto> i in (getFields().pairIterator()) {
            rv{i.key} = i.value.getInfo();
        }
        return rv;
    }

    #! Returns True if this type can be assigned from values of the argument type
    /** @throw TYPE-COMPARISON-ERROR more than 16384 alternatives of unions would have to be compared for the result

        @since DataProvider 3.49 the number of alternatives compared has a limit
    */
    bool isAssignableFrom(AbstractDataProviderType t) {
        *Type othertype = t.getValueType();
        if (!othertype) {
            return False;
        }
        return isAssignableFrom(othertype);
    }

    #! Returns True if this type can be assigned from values of the argument type
    bool isAssignableFrom(Type t) {
        # here and below: a method of an optional type is resolved at run time and then checked with the restrictions of
        # the calling code as well, so it is called on a variable that always has a type (qore#9939)
        *Type value_type = getValueType();
        if (!value_type) {
            return False;
        }
        Type thistype = value_type;
        return thistype.isAssignableFrom(t);
    }

    #/! Returns @ref True if this type has a default value
    /** @par Example:
        @code{.py}
    bool b = t.hasDefaultValue();
        @endcode

        @return @ref True if this type has a default value

        @note The base class method always returns @ref False

        @since DataProvider 3.0
    */
    bool hasDefaultValue() {
        return False;
    }

    #//! Returns the default value for the type or @ref nothing if the type has no default value
    /** @par Example:
        @code{.py}
    auto v = t.getDefaultValue();
        @endcode

        @return the default value for the type or @ref nothing if the type has no default value

        @note The base class method always returns @ref NOTHING

        @since DataProvider 3.0
    */
    auto getDefaultValue() {
    }

    #! Get allowed values
    *list<hash<AllowedValueInfo>> getAllowedValues() {
    }

    #! Get allowed values
    *hash<string, bool> getAllowedValueMap() {
    }

    #! Get the "allowed values creatable" flag
    bool getAllowedValuesCreatable() {
        return False;
    }

    #! Get element allowed values
    *list<hash<AllowedValueInfo>> getElementAllowedValues() {
    }

    #! Get allowed values
    *hash<string, bool> getElementAllowedValueMap() {
    }

    #! Get the "element allowed values creatable" flag
    bool getElementAllowedValuesCreatable() {
        return False;
    }

    #! Returns True if this type is a list
    /** @return @ref True if the values of the type are always lists, also if the type is optional; a union of a list with
        other types is no list, and neither is a type that takes any value.  The type of the value counts, not what is
        converted to it: \c softint takes a list and is no list, and \c softlist takes a single value and is a list
    */
    bool isList() {
        return getBaseTypeCode() == NT_LIST;
    }

    #! Returns True if the type must have a value
    bool isMandatory() {
        *Type value_type = getValueType();
        if (!value_type) {
            return True;
        }
        Type thistype = value_type;
        return !thistype.isOrNothingType();
    }

    #! Returns the given field, if present, or @ref nothing if not
    *AbstractDataField getField(string field_name) {
        return getFields(){field_name};
    }

    #! Returns True if the type is not a wildcard type
    bool hasType() {
        *Type value_type = getValueType();
        if (!value_type) {
            return True;
        }
        Type thistype = value_type;
        return thistype.hasType();
    }

    #! Returns the base type name for the type; must be a standard Qore base type name
    string getBaseTypeName() {
        *Type value_type = getValueType();
        if (value_type) {
            Type thistype = value_type;
            string name = thistype.getName();
            name =~ s/\*?(soft)?//;
            # remove any complex type information
            name =~ s/<.*>$//;
            # a Type subclass can give its own name, which is not a base type name; the base type is then that of the
            # Qore type it is based on
            if (!DataTypeMap{name}) {
                if (*string base_name = BaseTypeCodeNames{thistype.getBaseTypeCode()}) {
                    return base_name;
                }
            }
            return name;
        }
        return "all";
    }

    #! Returns the base type code for the type
    int getBaseTypeCode() {
        *Type value_type = getValueType();
        if (!value_type) {
            return NT_ALL;
        }
        Type thistype = value_type;
        return thistype.getBaseTypeCode();
    }

    #! Returns a hash of native base type code keys where no translations are performed; keys are type codes, not names
    *hash<string, bool> getDirectTypeHash() {
        *Type value_type = getValueType();
        if (value_type) {
            Type thistype = value_type;
            return {
                thistype.getBaseTypeCode(): True,
            };
        }
    }

    #! Returns the codes of the types of the values that the type has; keys are type codes
    /** In contrast to getDirectTypeHash(), the type of values that the type converts, for example to the encoding of its
        option \c string.encoding, is included.

        @return the codes of the types of the values that the type has, or @ref nothing if they are not known

        @since DataProvider 3.66
    */
    *hash<string, bool> getValueTypeCodes() {
        return getDirectTypeHash();
    }

    #! Returns True if the type also accepts @ref nothing
    bool isOrNothingType() {
        *Type value_type = getValueType();
        if (!value_type) {
            return False;
        }
        Type thistype = value_type;
        return thistype.isOrNothingType();
    }

    #! Returns True if the given type accepts no value: there is no type, or it is the @ref nothing type
    /** Use this to decide whether a request or response type describes a value: an action whose request type is the
        @ref nothing type takes no request, and one whose response type is the @ref nothing type returns no body.  A
        nothing type is an object, so testing the type for truth or existence counts it as present.

        @param type the type to check; may be @ref nothing

        @return True if \a type is missing or is the @ref nothing type (it accepts only @ref nothing); False if it
        accepts a value, including an "or nothing" type such as \c *string, which accepts a value or @ref nothing

        @since DataProvider 3.13
    */
    static bool isNothingType(*AbstractDataProviderType type) {
        return !type || type.getBaseTypeCode() == NT_NOTHING;
    }

    #! get the given field type if it exists, otherwise return @ref nothing
    *AbstractDataProviderType getFieldType(string field_name) {
        *AbstractDataField field = getField(field_name);
        if (field) {
            return field.getType();
        }
    }

    #! Returns the value of the given option
    auto getOptionValue(string opt) {
        return options{opt};
    }

    #! Returns options set on the type
    *hash<auto> getOptions() {
        return options;
    }

    #! Returns options with the publish flag set on the type
    /** @since DataProvider 3.0
    */
    *hash<auto> getPublicOptions() {
        return map {$1.key: $1.value}, options.pairIterator(), $1.value.publish;
    }

    #! sets the given option on the type
    /** @param opt the option to set
        @param value the value to set

        @throw TYPE-OPTION-ERROR invalid option or invalid option type
        @throw SANDBOX-REGISTRATION-ERROR the type is a shared object, and its options reach an object that is not
        frozen after the change; the options are restored (see changeOptions())

        @since DataProvider 3.28 a type that is a shared object shares the immutable values of its options (see
        shareHeldValues()) and refuses options that reach an object that is not frozen
    */
    setOption(string opt, auto value) {
        checkChange("options");
        # declared outside the condition: a variable declared in it is not in scope after the statement, where
        # "options" is the member that holds the values of the options set
        *hash<string, hash<DataProviderTypeOptionInfo>> supported = getSupportedOptions();
        # a key that is not valid in its encoding is no option, and cannot be looked up (a UTF-16 key raises
        # ENCODING-CONVERSION-ERROR) nor written (qore#9006)
        if (AbstractDataProvider::isEncodingInvalid(opt) || !supported{opt}) {
            throw "TYPE-OPTION-ERROR", sprintf("option %s is not supported by type %y; supported options: %y",
                AbstractDataProvider::getErrorName(opt), getName(), keys supported);
        }
        string value_type = value.type();
        if (value_type == "object") {
            value_type = value.fullType();
        }
        if (supported{opt}.type != value_type) {
            # the value of an option can be a credential, so a value that can hold one is not given, and a string
            # that is not valid in its encoding is described (qore#9006)
            string value_desc = (value.typeCode() == NT_HASH || value.typeCode() == NT_LIST
                    || value.typeCode() == NT_OBJECT)
                ? "the value is not given"
                : "value: " + AbstractDataProvider::getErrorValue(value);
            throw "TYPE-OPTION-ERROR", sprintf("type %y expects type %y for option %y; got type %y instead "
                "(%s)", getName(), supported{opt}.type, opt, value.type(), value_desc);
        }

        # a type that is not shared is changed without building the closure of changeOptions() (qore#8992)
        if (!SandboxManager::isSharedObject(self)) {
            setOptionIntern(opt, value);
            return;
        }
        changeOptions(sub () { setOptionIntern(opt, value); }, value);
    }

    #! sets options on the type
    /** @param options the options to set; unsupported options are ignored

        @throw TYPE-OPTION-ERROR invalid option type
        @throw SANDBOX-REGISTRATION-ERROR the type is a shared object, and its options reach an object that is not
        frozen after the change; the options are restored (see changeOptions())

        @since DataProvider 3.28 a type that is a shared object shares the immutable values of its options (see
        shareHeldValues()) and refuses options that reach an object that is not frozen
    */
    setOptions(hash<auto> options) {
        checkChange("options");
        # a type that is not shared is changed without building the closure of changeOptions() (qore#8992)
        if (!SandboxManager::isSharedObject(self)) {
            setOptionsIntern(options);
            return;
        }
        changeOptions(sub () { setOptionsIntern(options); }, options);
    }

    #! sets the options of setOptions()
    private setOptionsIntern(hash<auto> options) {
        foreach hash<auto> i in (getSupportedOptions().pairIterator()) {
            if (exists (auto value = options{i.key})) {
                string value_type = value.type();
                if (value_type == "object") {
                    value_type = value.fullType();
                }
                if (i.value.type == "list" && value_type != "list") {
                    value = (value,);
                } else if (i.value.type != value_type) {
                    # the value of an option can be a credential, so a value that can hold one is not given, and a
                    # string that is not valid in its encoding is described; the message had a place for the value
                    # but was given none (qore#9006)
                    string value_desc = (value.typeCode() == NT_HASH || value.typeCode() == NT_LIST
                            || value.typeCode() == NT_OBJECT)
                        ? "the value is not given"
                        : "value: " + AbstractDataProvider::getErrorValue(value);
                    throw "TYPE-OPTION-ERROR", sprintf("type %y expects type %y for option %y; got type %y instead "
                        "(%s)", getName(), i.value.type, i.key, value.type(), value_desc);
                }
                setOptionIntern(i.key, value);
            }
        }
    }

    #! Returns the value of the given tag
    auto getTag(string tag) {
        return tags{tag};
    }

    #! Returns tags set on the type
    *hash<auto> getTags() {
        return tags;
    }

    #! Sets the dynamic tag on the type
    setDynamicTag() {
        checkChange("options");
        tags.dynamic = True;
    }

    #! Marks the type, and the types and fields that it holds, as shared by every Program of the process
    /** For a type that a module builds in a call that a sandbox governs and then keeps for every caller, such as in a
        process-wide cache: sandboxed code cannot change it afterwards, as if code that no sandbox governs had created
        it (qore#6843, qore#6863).  It cannot be undone; a field or type that code adds to the type afterwards is
        frozen as well, with the types that it holds, also a type that sandboxed code created (qore#7728).

        Code that may share objects (see @ref Qore::SandboxManager::canShareObjects() "SandboxManager::canShareObjects()"),
        such as a shared REST schema that caches the types that it builds, also marks the type as a shared object
        (see @ref Qore::SandboxManager::shareObject() "SandboxManager::shareObject()"), so that sandboxed code cannot
        change its members in any way, also not with Reflection.  A type that was frozen by code that may not share
        objects, such as sandboxed code freezing a type of its own, is marked then, with the types and fields that it
        holds, when code that may share objects freezes it again, as when such code registers it in the process-wide
        type cache (qore#7735).  A type or field that sandboxed code created cannot be marked, so a type that is a
        shared object, or that is registered in the process-wide type cache, cannot hold one: registering such a type,
        or adding such a type or field to a type that is a shared object, raises \c DATA-PROVIDER-REGISTRATION-DENIED
        (qore#7740).  A type that belongs to the tenant of an isolation domain, as it was created for code that the
        sandbox of an isolation domain governs, cannot be frozen, as its tenant could change it for every other
        caller (qore#8966): a module that keeps the types that it builds for every caller builds them in code that
        no isolation domain governs.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the type belongs to the tenant of an isolation domain, or it holds a
        type or field that cannot be marked as a shared object

        @since DataProvider 3.12
    */
    freeze() {
        # a type that the tenant of an isolation domain owns is not shared by every Program: its tenant could change
        # it for every other caller (qore#8966)
        if (tenant_owned) {
            Priv::refuse_tenant_owned_share("data type", getName());
        }
        bool can_share = SandboxManager::canShareObjects();
        if (frozen) {
            if (SandboxManager::isSharedObject(self)) {
                # the process-wide type cache gets the type: every type and field that it holds, also one added
                # before, must be a shared object (qore#7740)
                # a type frozen where it could not share objects and marked later by a publication shares the immutable
                # values that it holds now, or a registry would refuse it (qore#8992); marking is idempotent
                if (can_share) {
                    sharePatternRegex();
                    shareHeldValues();
                }
                if (Priv::_freeze_requires_marking) {
                    Priv::check_held_shared(self);
                }
                return;
            }
            # a type frozen where it could not be marked as a shared object is marked, with the types and fields that
            # it holds, when code that may share objects freezes it again (qore#7735)
            if (!can_share) {
                return;
            }
        } else if (SandboxManager::isSharedObject(self)) {
            # a type that is a shared object before it is frozen (one that a publication marked: see
            # SandboxManager::freezePublishedObjects()) is frozen in its update scope, as its reader can be restricted
            SandboxManager::updateSharedObject(self, sub () {
                frozen = True;
                shared_object = True;
            });
        } else {
            # a type that a process-wide registration accepted before it was frozen (with the graph of another value)
            # and that is not shared gets no update scope: code that a sandbox governs sets the flags with the checks
            # of a registered object, which allow plain data; code under an isolation domain, which they refuse any
            # change, cannot set them (qore#8934)
            if (!Priv::write_unshared_cache(self, sub () {
                frozen = True;
                shared_object = True;
            })) {
                # the shared_object flag guards the type against changes (checkChange()): a type that already has
                # it (one that host code created) is left as it is; one that does not cannot be frozen here.  The
                # types and fields that a type left as it is holds are not frozen here either (freezeImpl() is not
                # called): one that does not have the flag keeps it unset, and code under an isolation domain still
                # cannot change it, as the core refuses it any change of a registered object
                if (!shared_object) {
                    throw "SANDBOX-REGISTRATION-ERROR", sprintf("a data provider type of class '%s' that a "
                        "process-wide registration accepted and that is not shared cannot be frozen by code that a "
                        "sandbox with an isolation domain governs, which cannot change it; freeze it with other code "
                        "(qore#8934)", self.className());
                }
                return;
            }
        }
        # marked before the types and fields that it holds, so that a type that holds itself, directly or through
        # them, is not frozen again
        if (can_share) {
            # not vouched for: a registry that freezes the type checks what it holds then, also below its root
            # (qore#8992)
            SandboxManager::shareObject(self, False);
            # the immutable values that it holds (a Type, a TypedHash, a TimeZone, the Regex of its pattern) are
            # shared with it: every caller of a registry would share them, and a registry refuses a type that reaches
            # an object that is not frozen (qore#8992)
            sharePatternRegex();
            shareHeldValues();
        }
        # a type that refers to itself is reached again while its fields are being frozen: it is checked below, once all
        # are (qore#10289)
        string freezing = get_object_unique_hash(self);
        if (can_share) {
            Priv::_freezing{freezing} = True;
        }
        on_exit if (can_share) {
            remove Priv::_freezing{freezing};
        }
        freezeImpl();
        # a type that is a shared object holds only shared objects: a type or field that sandboxed code created
        # cannot be marked (its methods run under that code's sandbox), and its creator could delete it (qore#7740)
        if (can_share) {
            Priv::check_held_shared(self, True);
        }
    }

    #! Freezes the type as freeze() does, unless the tenant of the calling code owns it
    /** For a type that the calling code keeps in a cache of its own, such as a cache of its %Program or of a schema
        that it owns: a type that belongs to the tenant of an isolation domain cannot be frozen (see freeze()); one
        that belongs to the tenant of the calling code (see createsTenantTypes()) is left as it is, as only that
        tenant and code that no sandbox governs change it (qore#8966).  Every other type is frozen.  Code that keeps
        the type for other callers, such as in a process-wide cache, uses freeze(), which refuses a type of a tenant.

        @return @ref True if the type was frozen, @ref False if it belongs to the tenant of the calling code

        @throw DATA-PROVIDER-REGISTRATION-DENIED the type belongs to the tenant of an isolation domain that is not the
        tenant of the calling code, or it cannot be marked as a shared object; see freeze()

        @since DataProvider 3.15
    */
    bool freezeForCaller() {
        if (tenant_owned && DataProviderSandboxState::callerHasTenant()
            && SandboxManager::isObjectOwnedByCaller(self)) {
            return False;
        }
        freeze();
        return True;
    }

    #! Returns @ref True if the data types and fields that library code creates for the calling code belong to its tenant
    /** They do if the sandbox of one @ref sandbox_isolation_domains "isolation domain" governs the calling code at the
        enforcement level of tenant isolation and the code is not restricted: such a type or field is not a shared
        object, only its tenant and code that no sandbox governs change it, and it cannot be frozen (see freeze() and
        freezeForCaller()).  Decided only by the state of the sandboxes that govern the calling code (qore#8966).

        @return @ref True if the types and fields that library code creates for the calling code belong to its
        tenant

        @since DataProvider 3.15
    */
    static bool createsTenantTypes() {
        return DataProviderSandboxState::callerHasTenant();
    }

    #! Returns @ref True if a type build of a schema module that runs now builds the types of the tenant of the calling code
    /** It does if the calling code has a tenant (see createsTenantTypes()), and either the tenant's own code called
        the code of the tenant build modules (RestSchemaValidator, OpenApi3, Swagger, RestSchemaActions, Mapper,
        TableMapper, SqlUtil and the SqlUtil drivers that create types, see
        DataProviderSandboxState::TenantBuildModules) alone, which then calls this method, or that code runs a build
        that the tenant's own code started in a tenant build scope (see runTenantTypeBuild()).  Trusted code that
        calls a method of an object of the tenant's, such as a schema that the tenant's code constructed, acts for
        the tenant, and has its tenant, but the types that the schema modules build for it are not the tenant's; nor
        are those that they build for the code of another module that the tenant's code calls in its build (fail
        closed; qore#8966)

        @return @ref True if a type build of a schema module that runs now builds the types of the tenant of the calling
        code

        @since DataProvider 3.15
    */
    static bool buildsForCallerTenant() {
        # code that no sandbox governs has no tenant (see createsTenantTypes()): tested first, as the schema modules
        # ask on every lookup, and such code is their common caller (qore#8966)
        return SandboxManager::isSandboxed() && DataProviderSandboxState::buildsForCallerTenant();
    }

    #! Runs a type build of a schema module, whose types belong to the tenant of the calling code (qore#8966)
    /** The types and fields that a tenant build module (RestSchemaValidator, OpenApi3, Swagger, RestSchemaActions,
        Mapper, TableMapper, SqlUtil and the SqlUtil drivers that create types) creates
        in a build that it runs for the code of a tenant (see createsTenantTypes()) belong to that tenant, so that
        the module can complete them; the build runs in a tenant build scope, which is bound to the run of the
        module's code that called this method: the types that other code creates in the build, such as a module that
        keeps types in a process-wide cache of its own, or the code of another %Program that the build calls back,
        are classified as outside of it, and so are those of a build of another schema that runs in it with
        runNonTenantTypeBuild().  The scope ends with the build, also when it fails, and a thread that the build starts is
        not in it.  For code that a sandbox governs, only the unrestricted code of a schema module calls this
        method; code that no sandbox governs, and code without a tenant, runs the build directly.

        @param build the build

        @return the value that \a build returns

        @throw DATA-PROVIDER-TENANT-BUILD-ERROR the immediate caller is sandboxed code, or acts for it, or is not the
        code of a schema module

        @since DataProvider 3.15
    */
    static auto runTenantTypeBuild(code build) {
        return DataProviderSandboxState::runTenantTypeBuild(build);
    }

    #! Runs a type build that builds for no tenant, outside of any tenant build scope (see runTenantTypeBuild())
    /** A tenant build scope that is open on the current thread is suspended for the build and restored on every path
        out of it, also an exception, so that the types and fields that the build creates are classified as outside
        of a scope: a schema module runs the builds of a schema that does not build types for the calling tenant
        (such as a shared schema whose schema object the tenant reaches from a schema that it owns) with it, so that
        a type cached by that schema never belongs to the tenant of an enclosing build (qore#8966).  It can only take
        types away from a tenant, so any code can call it.

        @param build the build

        @return the value that \a build returns

        @since DataProvider 3.15
    */
    static auto runNonTenantTypeBuild(code build) {
        return DataProviderSandboxState::runOutsideTenantBuildScope(build);
    }

    #! Runs a type build of a schema that every caller shares, whose types nobody changes afterwards
    /** For the code of a tenant (see createsTenantTypes()) that asks for a type of a schema that it does not own: the
        types and fields that the code of the schema modules (see runTenantTypeBuild()) creates in the build are not
        shared objects, so that the build can complete them, and they belong to no tenant: only the build changes them,
        and neither the tenant nor any other code changes them once it has ended, also with an exception.  A thread that
        the build starts is not in it.  For any other caller, the build runs directly

        @param build the build

        @return the value that \a build returns

        @since DataProvider 3.71
    */
    static auto runImmutableTypeBuild(code build) {
        return DataProviderSandboxState::runImmutableTypeBuild(build);
    }

    #! Returns @ref True if the calling code is not in a build with runImmutableTypeBuild(), but would need one
    /** @since DataProvider 3.71
    */
    static bool needsImmutableTypeBuild() {
        return SandboxManager::isSandboxed() && DataProviderSandboxState::needsImmutableBuild();
    }

    #! Returns @ref True if a tenant build scope is open on the current thread (see runTenantTypeBuild())
    /** @since DataProvider 3.15
    */
    static bool inTenantTypeBuild() {
        return DataProviderSandboxState::inTenantBuildScope();
    }

    #! Makes a copy of the type that belongs to the code that makes it
    /** A copy is a new type: it is shared only if code that no sandbox governs makes it, as for a type that such code
        creates, whatever the type copied was (qore#6843).  A copy that code governed by the sandbox of an isolation
        domain makes of a type of that tenant belongs to the tenant, as a new type does (qore#8966); a copy of a type
        that no tenant owns, such as a shared type, is classified as the copy of code that no isolation domain
        governs is, as the copy is not handed to the tenant.  The types and fields that the copy holds are those of
        the type copied.

        @since DataProvider 3.12
    */
    copy() {
        shared_object = SandboxManager::createsSharedObjects();
        tenant_owned = False;
        remove immutable_build;
        initTenantOwnership();
        frozen = False;
    }

    #! Gives the new type to the tenant of the calling code if the sandbox of one isolation domain governs that code
    /** Called first by every constructor and by copy(), before the type can be changed; not in the initialization of
        a member, which a copy and a deserialization run again where the object is not available (qore#8966)
    */
    private:internal initTenantOwnership() {
        # no call where no tenant build scope is open on the current thread (the cost of the common path)
        if (Priv::_tenant_build_scope) {
            if (DataProviderSandboxState::takeForCallerTenant(self)) {
                tenant_owned = True;
                shared_object = False;
            } else if (*int id = DataProviderSandboxState::getImmutableBuildId()) {
                immutable_build = id;
                shared_object = False;
            }
        }
    }

    #! Freezes a type or field that the type holds from now on, as it is frozen; see freeze()
    /** A type or field added to a type that is a shared object must be marked as one as well (qore#7740)

        @throw DATA-PROVIDER-REGISTRATION-DENIED this type is a shared object, and the type or field added, or a type
        or field that it holds, cannot be marked as one, as sandboxed code created it
        @throw SANDBOX-REGISTRATION-ERROR this type is a shared object, and the type or field added reaches an object
        that is not frozen (qore#8992)
    */
    private freezeHeld(object held) {
        freezeHeldList((held,));
    }

    #! A governed writer can attach an already published child, but cannot publish one through a member update
    private:internal checkPublishedChildren(list<object> held) {
        foreach object child in (held) {
            if (!SandboxManager::isRegisteredObject(child) || !SandboxManager::isSharedObject(child)) {
                throw "SANDBOX-REGISTRATION-ERROR", "a governed caller can attach only a published child to a "
                    "registered type";
            }
        }
    }

    #! Validates child objects before a published type calls their accessors
    private checkHeldList(list<object> held) {
        if (SandboxManager::isSharedObject(self) && SandboxManager::isRegisteredObject(self)) {
            if (SandboxManager::isSandboxed()) {
                checkPublishedChildren(held);
            }
            DataProvider::checkPublication(held);
        }
    }

    #! Checks all incoming children together before freezing or attaching any of them
    private freezeHeldList(list<object> held) {
        if (SandboxManager::isSharedObject(self) && SandboxManager::isRegisteredObject(self)) {
            if (SandboxManager::isSandboxed()) {
                checkPublishedChildren(held);
            } else {
                DataProvider::freezePublishedObjects(held);
                # every caller of the registry that published this type would share what the type or field holds, also
                # an object that is not a type or a field, which the publication does not freeze: refused, as for a
                # frozen type below (qore#8992)
                map Priv::freeze_for_shared($1), held;
                SandboxManager::checkPublishedObjects(held);
            }
            return;
        }
        if (!frozen) {
            return;
        }
        if (SandboxManager::isSharedObject(self)) {
            map Priv::freeze_for_shared($1), held;
            # every caller of a registry that published this type would share what the type or field holds, also an
            # object that is not a type or a field; a type or field that never passed such a check is walked, its
            # members at every access level (qore#8992)
            SandboxManager::checkPublishedObjects(held);
        } else {
            map $1.freeze(), held;
        }
    }

    #! Marks the immutable values that the type holds as shared; see freeze()
    /** The base class method does nothing.  A type that holds an object that is not a type or a field (see getHeld())
        in a member of its own, such as a \c Type, a \c TypedHash or a \c TimeZone, overrides it to share it with
        \c checked @ref False (see @ref Qore::SandboxManager::shareObject() "SandboxManager::shareObject()"; the
        default vouches for everything that the object holds, and an object of a subclass of such a class can hold
        members of its own, which the check of the registry then does not walk), and calls the method of its base
        class: a registry that publishes the type, such as the process-wide type cache, refuses a type that reaches an
        object that is not frozen, as every caller of the registry would share it (qore#8992).  Called only by code that
        may share objects, once the type itself is marked as a shared object; it must not change the type.

        @since DataProvider 3.28
    */
    private shareHeldValues() {
    }

    #! Marks the compiled Regex of the type's pattern constraint, if any, as shared
    /** As shareHeldValues() marks the values that a subclass holds; a Regex cannot be changed once it is created.
        Called where shareHeldValues() is called, as overrides of that method need not call the method of this class
        (qore#8992)
    */
    private:internal sharePatternRegex() {
        *hash<auto> pc = pattern_cache;
        if (pc.re) {
            # without the vouch, as the other immutable values (shareHeldValues()): it holds nothing
            SandboxManager::shareObject(pc.re, False);
        }
    }

    #! Returns the types and fields that the type holds, which a type that is a shared object must hold as such
    /** The base class method returns @ref NOTHING; a type that holds other types or fields overrides it, as it
        overrides freezeImpl()
    */
    private *list<object> getHeld() {
    }

    #! Returns the types and fields that the type holds; for the check of a type that is a shared object
    /** @since DataProvider 3.13
    */
    final *list<object> getHeldTypesAndFields() {
        return getHeld();
    }

    #! Marks the types and fields that the type holds as shared; see freeze()
    /** The base class method does nothing; a type that holds other types or fields overrides it.  It must only freeze
        what the type holds and not change the type itself, which is marked as a shared object before it is called
        (see freeze()); a type that overrides it also overrides getHeld(), which returns what it freezes, so that the
        check of a shared type sees it (qore#7740)
    */
    private freezeImpl() {
    }

    #! Raises an exception if the caller cannot change this type, because it is shared by every Program of the process or another tenant owns it
    /** For the methods of subclasses that change the type; public, so that a subclass declared in a sandboxed Program
        can call it.  A type that is shared by every %Program can be changed by code that creates shared objects
        (trusted code, also where a trusted, governed, sandbox without an isolation domain governs it), by the
        registry's own changes while a registration that the value-aware checks allowed runs detached, and, under a
        sandbox with an isolation domain (the tenant boundary for process-wide state), only by the tenant whose
        sandbox created the type (see Qore::SandboxManager::isObjectOwnedByCaller()); restricted code and code that
        acts for it cannot change it (all fail closed; qore#7879, qore#7745).

        A type that is created for code that the sandbox of an isolation domain governs, also by library code, belongs
        to that tenant and is not shared: only the tenant and code that no sandbox governs can change it (qore#8966;
        see DataProviderSandboxState::takeForCallerTenant())

        A type that a schema module creates in a build with runImmutableTypeBuild() is changed only by that build, and
        by nobody once the build has ended.

        @param what what is changed, for the error message

        @throw SANDBOX-REGISTRATION-ERROR the type is shared, and the caller is restricted or acts for restricted
        code, or a sandbox with an isolation domain (or a mixed or unresolvable one) governs it and did not create the
        type; or only the build that created the type changes it
        @throw SANDBOX-OBJECT-ACCESS-ERROR the tenant of an isolation domain owns the type, and the caller's sandbox
        does not own it

        @since DataProvider 3.12
    */
    checkChange(string what) {
        if (immutable_build && !DataProviderSandboxState::isInImmutableBuild(immutable_build)) {
            DataProviderSandboxState::refuseImmutableChange(sprintf("change the %s of data type %y", what, getName()));
        }
        if (shared_object || SandboxManager::isSharedObject(self)) {
            if (!DataProviderSandboxState::mayChangeShared(self)) {
                DataProviderSandboxState::refuseSharedChange(sprintf("change the %s of data type %y", what,
                    getName()));
            }
        } else if (tenant_owned && !SandboxManager::isObjectOwnedByCaller(self)) {
            # the message is made only for a refusal: a type that is being constructed may have no name yet (qore#9189)
            DataProviderSandboxState::checkTenantChange(self, sprintf("change the %s of data type %y", what,
                getName()));
        }
    }

    #! Returns @ref True if only the type build that created the type can change it (see checkChange())
    private final bool isChangedByBuildOnly() {
        return exists immutable_build;
    }

    #! Returns a "soft" type equivalent to the current type
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable "soft" type

        @return a "soft" type equivalent to the current type
    */
    AbstractDataProviderType getSoftType() {
        return self;
    }

    #! Returns the soft type for \a type, reusing the one already made for it in this conversion
    /** Preserves the identity of a type shared by more than one parent: without this, each path to a shared type
        converts it again, which is exponential in the depth of the graph, and a recursive type never terminates.

        The memo lives only for the duration of the outermost conversion, so no state is shared between calls or
        between threads, and a later call sees any change made to the source graph in the meantime.

        @param type the source type to convert

        @return the soft type equivalent to \a type

        @since DataProvider 3.8
    */
    static AbstractDataProviderType getSoftTypeShared(AbstractDataProviderType type) {
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        string uh = Priv::get_described_identity(type);
        # publishSoftType() publishes a type for the one object that it is given, whatever other types of the same
        # hashdecl were converted to
        if (*hash<SoftTypeMemoInfo> cached = smap{get_object_unique_hash(type)} ?? smap{uh}) {
            return cached.soft;
        }
        AbstractDataProviderType rv = type.getSoftType();
        # a composite type publishes its own placeholder before converting its fields; keep that object
        if (*hash<SoftTypeMemoInfo> published = smap{uh}) {
            return published.soft;
        }
        smap{uh} = <SoftTypeMemoInfo>{
            "src": type,
            "soft": rv,
        };
        return rv;
    }

    #! Returns the soft types for \a types, converting each type shared between them only once
    /** @param types the source types to convert

        @return the soft types equivalent to \a types, in the same order

        @since DataProvider 3.8
    */
    static list<AbstractDataProviderType> getSoftTypesShared(list<AbstractDataProviderType> types) {
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        return map AbstractDataProviderType::getSoftTypeShared($1), types;
    }

    #! Publishes the soft type of a composite type before its members are converted
    /** A recursive edge back to \a src then resolves to \a soft instead of converting \a src again.  It is used for the
        object \a src only, not for other types of the same @ref hashdecl "hashdecl".

        @param src the source type being converted
        @param soft the soft type being built for \a src

        @since DataProvider 3.8
    */
    static publishSoftType(AbstractDataProviderType src, AbstractDataProviderType soft) {
        if (sdepth) {
            smap{get_object_unique_hash(src)} = <SoftTypeMemoInfo>{
                "src": src,
                "soft": soft,
            };
        }
    }

    #! Starts a soft conversion scope; a composite type holds one while converting its members
    /** A composite type must hold a scope for the whole of its member conversion; the memo is released by the
        outermost scope, so without one each member would be converted with a memo of its own, and types shared
        between the members would be converted once per member.

        @since DataProvider 3.8
    */
    static softTypeScopeEnter() {
        if (!sdepth) {
            Priv::soft_identities = Priv::open_type_identities();
        }
        ++sdepth;
    }

    #! Ends a soft conversion scope, releasing the memo with the outermost one
    /** Call this from an @ref on_exit "on_exit" block, so that the memo is also released when a conversion fails.

        @since DataProvider 3.8
    */
    static softTypeScopeExit() {
        if (!--sdepth) {
            remove smap;
            if (Priv::soft_identities) {
                remove Priv::type_identities;
            }
        }
    }

    #! Returns an "or nothing" type equivalent to the current type
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable "or nothing" type

        @return an "or nothing" type equivalent to the current type

        @note recursively updates fields to "or nothing" types as well
    */
    AbstractDataProviderType getOrNothingType() {
        return self;
    }

    #! Returns a mandatory (i.e. not "or nothing") type equivalent to the current type
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable mandatory type

        @return a mandatory (i.e. not "or nothing") type equivalent to the current type

        @since DataProvider 3.0
    */
    AbstractDataProviderType getMandatoryType() {
        return self;
    }

    #! Returns any example value for type, if any
    /** @param emap a hash to ensure that examples are only produced once
        @param fname any field context for the value

        @return a value accepted by this type, or @ref nothing if no valid example can be generated

        @note Generated examples larger than 1000 values are omitted to bound validation of shared type graphs; there is
        also no example if more than 10000 values would have to be made and checked for it, or 25000 for all examples in
        one description of a type.  A value is counted when it is made and in the check of each type that holds it.

        @since DataProvider 3.0
        @since DataProvider 3.49 the number of values made for examples has a limit
    */
    auto getExampleValue(*hash<string, bool> emap, *string fname) {
        # a hashdecl that refers to itself has a new type object at each reference
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        string u = Priv::get_described_identity(self);

        # "emap" is passed by value, so it only tracks types on the current path; a type object shared by more than
        # one parent (i.e. any shared subtype in a type DAG) therefore has its example value rebuilt at every
        # occurrence, which is exponential in the depth of the graph.  Memoize per traversal instead: values are
        # shared by reference, so this bounds the time and the memory by the number of distinct (type, field) pairs
        # the outermost call sets the limit for the whole example and removes what is kept for it on every way out, also
        # if the caller gives \a emap
        bool first_example = Priv::open_examples();
        on_exit if (first_example) {
            remove Priv::exmade;
        }
        bool outermost = !exlimit;
        if (outermost) {
            exlimit = min(exmade + Priv::MaxExampleValues, Priv::MaxDescriptionExampleValues);
        }
        on_exit if (outermost) {
            remove exlimit;
            remove exmap;
            remove extrunc;
        }
        # scalar examples depend on the field name (see NT_STRING below), so it forms part of the key
        string ck = u + "-" + (fname ?? "");
        if (*hash<auto!> cached = exmap{ck}) {
            return cached.value;
        }

        if (emap{u}) {
            # the value of a type truncated by a cycle depends on the path taken to reach it, so it cannot be
            # memoized; count truncations so that every type on the cycle's path is excluded from the cache too
            extrunc = (extrunc ?? 0) + 1;
            return;
        }
        # checked before anything below the type is made: the values of a type under different names, such as the keys
        # of a hash, are different examples, and a type truncated by a cycle is made again
        if (exmade >= exlimit) {
            return;
        }
        ++exmade;
        emap{u} = True;

        int trunc0 = extrunc ?? 0;
        auto rv = getExampleValueImpl(emap, fname);
        if (exmade >= exlimit) {
            # parts can be missing, so there is no example
            return;
        }
        if (exists rv) {
            int budget = 1000;
            if (!AbstractDataProviderType::exampleFitsBudget(rv, \budget)) {
                # A small shared type DAG can describe an exponentially large value. Do not expand it during
                # validation after the memoized generator has finished building its shared representation.
                remove rv;
                exmade += 1000;
            } else {
                exmade += 1000 - budget;
                try {
                    rv = acceptsValue(rv);
                } catch (hash<ExceptionInfo> ex) {
                    # Examples are optional metadata; a placeholder must never violate the type's constraints.
                    remove rv;
                }
            }
        }
        if ((extrunc ?? 0) == trunc0) {
            exmap{ck} = {"set": True, "value": rv};
        }
        return rv;
    }

    #! Bounds the expanded size of a generated example before recursive type validation
    private static bool exampleFitsBudget(auto value, reference<int> budget) {
        if (--budget < 0) {
            return False;
        }
        if (value.typeCode() == NT_HASH || value.typeCode() == NT_LIST) {
            foreach auto child in (value.iterator()) {
                if (!AbstractDataProviderType::exampleFitsBudget(child, \budget)) {
                    return False;
                }
            }
        }
        return True;
    }

    #! Returns any example value for the type; cycle detection and memoization are handled by the caller
    /** @param emap a hash to ensure that examples are only produced once
        @param fname any field context for the value

        @since DataProvider 3.6
    */
    private auto getExampleValueImpl(*hash<string, bool> emap, *string fname) {
        if (*hash<string, AbstractDataField> fields = getFields()) {
            # do not return example values for complex "or nothing" types
            if (isOrNothingType()) {
                return;
            }
            hash<auto> rv = {};
            foreach hash<string, auto> entry in (fields.pairIterator()) {
                AbstractDataField field = entry.value;
                auto value = field.getExampleValue(emap, entry.key);
                if (exists value) {
                    rv{entry.key} = value;
                } else if (field.isMandatory() || field.getAttributes().required) {
                    # Required nullable fields still need a key; optional fields without an example are omitted.
                    rv{entry.key} = NOTHING;
                }
            }
            return rv;
        }
        int t = getBaseTypeCode();
        switch (getBaseTypeCode()) {
            case NT_INT: return 100;
            case NT_STRING: return fname.val() ? sprintf("Example %s", fname) : "example string";
            case NT_BOOLEAN: return True;
            case NT_FLOAT: return 3.1415927;
            case NT_NUMBER: return 3.1415927n;
            # Examples describe the type, not the time metadata was requested. A fixed UTC
            # sample also makes nested examples stable across processes and time zones.
            case NT_DATE: return 2000-01-01T00:00:00Z;
            case NT_BINARY: return <abcd>;
            case NT_LIST: {
                # do not return example values for complex "or nothing" types
                if (isOrNothingType()) {
                    return;
                }
                if (*AbstractDataProviderType etype = getElementType()) {
                    return map etype.getExampleValue(emap, fname), xrange(1);
                }
                return (1, 2);
            }
            case NT_HASH: {
                # do not return example values for complex "or nothing" types
                if (isOrNothingType()) {
                    return;
                }
                *AbstractDataProviderType etype = getElementType();
                if (!etype && self.hasCallableMethod("getDefaultOtherElementType")) {
                    etype = cast<object>(self).getDefaultOtherElementType();
                }
                if (etype) {
                    return map {$1: etype.getExampleValue(emap, fname ? fname + "." + $1 : $1)}, ("a", "b");
                }
                return {"a": 1, "b": "two"};
            }
            case NT_ALL: return "any value";
            case NT_NOTHING: return;
        }
        throw "DATA-ERROR", sprintf("do not have example data for type %y (base type %y)", getName(),
            getBaseTypeName());
    }

    #! Returns the type's display name
    /** @return the type's display name

        @since DataProvider 3.0
    */
    string getDisplayName() {
        return path ?? AbstractDataField::getDisplayName(getName());
    }

    #! Returns the type's short description
    /** @return the plain-text short description for the type

        @since DataProvider 3.0
    */
    string getShortDescription() {
        return AbstractDataField::getShortDescription(getDesc());
    }

    #! Returns the type name
    abstract string getName();

    #! Returns the base type for the type, if any
    abstract *Type getValueType();

    #! Returns the subtype (for lists or hashes) if there is only one
    abstract *AbstractDataProviderType getElementType();

    #! Returns the fields of the data structure; if any
    abstract *hash<string, AbstractDataField> getFields();

    #! Returns a hash of types accepted by this type; keys are type names
    abstract hash<string, bool> getAcceptTypeHash(*bool simple);

    #! Returns a hash of types returned by this type; keys are type names
    abstract hash<string, bool> getReturnTypeHash(*bool simple);

    #! Returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @note The conversion to a type that uses a @ref hashdecl "hashdecl" can initialize the members that \a value
        does not give: code that is given the type can have the member initializers run and can see their values, so
        they must not compute confidential values or perform privileged actions (see
        @ref sandbox_hashdecl_initializers).
    */
    abstract auto acceptsValue(auto value);

    #! Returns an appropriate object for the given type
    static AbstractDataProviderType get(Type type, *hash<auto> options, *hash<auto> tags,
            auto default_value, *hash<NameDescInfo> attr) {
        # the types that the factory creates for the tenant's code belong to the tenant; code that no sandbox
        # governs has no tenant and opens no factory scope, the common path (qore#8966)
        *hash<TenantBuildScope> saved_scope;
        bool scoped = SandboxManager::isSandboxed()
            && DataProviderSandboxState::openFactoryScope(\saved_scope);
        on_exit if (scoped) {
            DataProviderSandboxState::closeTenantBuildScope(saved_scope);
        }
        if (type.isTypedHash()) {
            return new HashDeclDataType(type, options, tags, default_value, attr);
        } else if (type.getBaseTypeCode() == NT_HASH) {
            return new QoreHashDataType(type, options, tags, default_value, attr);
        } else if (type.getBaseTypeCode() == NT_STRING && !type.isOutputCompatible(BinaryType)) {
            return new QoreStringDataTypeBase(type, options, tags, default_value, attr);
        } else if (type.getBaseTypeCode() == NT_BOOLEAN) {
            # like strings, booleans are converted from strings with validation, so that e.g. "x" is not true
            return new QoreBoolDataTypeBase(type, options, tags, default_value, attr);
        }
        return new QoreDataType(type, options, tags, default_value, attr);
    }

    #! Returns an appropriate object for the given type
    /** @param typename the name of the type; should be a valid Qore type string
        @param options type options for the data type object

        @throw UNKNOWN-TYPE the type string has more than 4096 bytes, or it is a union with more than 128 alternatives or
        with an empty one

        @since DataProvider 3.49 the type string and the number of alternatives have limits
    */
    static AbstractDataProviderType get(string typename, *hash<auto> options) {
        # the types that the factory creates for the tenant's code belong to the tenant; code that no sandbox
        # governs has no tenant and opens no factory scope, the common path (qore#8966)
        *hash<TenantBuildScope> saved_scope;
        bool scoped = SandboxManager::isSandboxed()
            && DataProviderSandboxState::openFactoryScope(\saved_scope);
        on_exit if (scoped) {
            DataProviderSandboxState::closeTenantBuildScope(saved_scope);
        }
        if (*list<string> union_types = AbstractDataProviderType::splitTypeUnion(typename)) {
            return new QoreUnionDataType(union_types);
        }
        if (*Type t = DataTypeMap{typename}) {
            return Priv::get_data_type(t, options);
        }
        # class-backed named types (e.g. "file", "rgbcolor", "email", "uuid") live only in
        # NamedClassBackedTypeMap, not DataTypeMap
        if (*AbstractDataProviderType adt = NamedClassBackedTypeMap{typename}) {
            return adt;
        }
        return Priv::get_data_type(new Type(typename), options);
    }

    #! Split a type string into top-level union alternatives
    /** @param typename the type string to split
        @return a list of top-level union alternatives, or @ref NOTHING if the type is not a union

        @throw UNKNOWN-TYPE a top-level union delimiter has an empty type alternative, the type string is too long, or
        the union has more than 128 alternatives

        @since DataProvider 3.5.1
        @since DataProvider 3.49 the type string and the number of alternatives have limits
    */
    static *list<string> splitTypeUnion(string typename) {
        Priv::check_type_text(typename);
        if (typename.find("|") < 0) {
            return;
        }

        # the text is read as bytes, as all delimiters are ASCII characters
        string text = typename.encoding() == "UTF-8" ? typename : convert_encoding(typename, "UTF-8");
        binary data = binary(text);
        int angle_depth = 0;
        int square_depth = 0;
        int paren_depth = 0;
        int start = 0;
        list<string> rv = ();
        int count = 0;

        code<nothing(int)> add = sub (int end) {
            string alternative = end > start ? trim(data.substr(start, end - start).toString("UTF-8")) : "";
            if (!alternative.val()) {
                throw "UNKNOWN-TYPE", sprintf("invalid union type %y: empty alternative",
                    Priv::get_type_text_shown(typename));
            }
            if (++count <= Priv::MaxTypeTextAlternatives) {
                rv += alternative;
            }
            start = end + 1;
        };

        int size = data.size();
        for (int i = 0; i < size; ++i) {
            switch (data[i]) {
                case 0x3c: ++angle_depth; break;                        # <
                case 0x3e: if (angle_depth) --angle_depth; break;       # >
                case 0x5b: ++square_depth; break;                       # [
                case 0x5d: if (square_depth) --square_depth; break;     # ]
                case 0x28: ++paren_depth; break;                        # (
                case 0x29: if (paren_depth) --paren_depth; break;       # )
                case 0x7c:                                              # |
                    if (!angle_depth && !square_depth && !paren_depth) {
                        add(i);
                    }
                    break;
            }
        }

        if (!rv) {
            return;
        }
        add(size);
        if (count > Priv::MaxTypeTextAlternatives) {
            throw "UNKNOWN-TYPE", sprintf("cannot use a union that starts with type %y: it has %d alternatives; a "
                "union given as text can have at most %d", Priv::get_type_text_shown(rv[0]), count,
                Priv::MaxTypeTextAlternatives);
        }
        return rv;
    }

    #! Returns an appropriate object for the given type description
    /** @param info the description of the type, as returned by getInfo(); a reference in it
        (@ref DataProvider::DataTypeInfo::type_ref "type_ref") is resolved in the type table that the description
        gives in @ref DataProvider::DataTypeInfo::type_graph "type_graph", or by getFromGraph()

        @return the type registered with the description's \c path in this process, if any, otherwise a type
        restored from the structure in the description

        @throw UNKNOWN-TYPE the name of a type that only its name describes (without alternatives, fields, an element
        type or a type of other fields) has more than 4096 bytes, or the name of a list with a described element type
        or of a hash type with a described type of other fields has more than 20480 bytes
        @throw TYPE-ARG-ERROR the description has a \c path that is not registered in this process, and no name or
        base type to restore the type from, or it refers to a type graph that it is not part of, or it is nested in
        more than 256 levels, or it is shortened (@ref DataProvider::DataTypeInfo::shortened "shortened") and has no
        \c path that is registered in this process

        @note Each type of a description is restored once: a type described again at another place in the
        description, which has the same \c unique_key and name, is the type already restored, and a recursion marker
        (a description with @ref True in \c recursive) is the enclosing type it refers to.  A recursive type is
        therefore restored as a cycle, types that the description shares are shared, and the time and memory
        restoring takes are proportional to the number of distinct types, not to the size of the description, in
        which a type is described again at every path to it.  In earlier versions, every occurrence was restored as a
        type of its own, and a recursion marker as a type without fields.

        @note A list type is restored as a @ref SoftListDataType if the description says it is a soft list
        (@ref DataProvider::DataTypeInfo::soft_list "soft_list"); in a description written by an earlier version,
        which does not say so, if its name is a soft list type name such as \c "softlist<string>" or
        \c "*softlist<string>"

        @note A type path, such as one registered when a provider app is loaded, identifies the registered type
        only in a process where that registration has been made.  Elsewhere the type is restored from its
        description, like a type without a path: it has the described structure, constraints, and path, but not
        any custom behavior of the original type's class

        @note A type named otherwise than its Qore type, such as a scalar type named for what it holds, keeps its name,
        and a type with options whose name is that of a shared named type such as \c "file" is a copy of the shared
        type with the options; an object type of a class that cannot be resolved here is an
        @ref ObjectClassNameDataType

        @note The fields of a restored type are @ref DescribedDataField objects, which give the example that their
        descriptions give, and none if the description gives none

        @note The type of a @ref hashdecl "hashdecl" accepts a value without a member, and so does the type that is
        restored from its description (see the attribute \c qore_optional_member in
        @ref DataProvider::DataFieldInfo::attr "DataFieldInfo::attr"); the member then has no value.  A description
        written by an earlier version does not say so, and the type restored from it requires the member

        @since DataProvider 3.49 the name and the levels of the description have limits
    */
    static AbstractDataProviderType get(hash<DataTypeInfo> info) {
        # the types that the factory creates for the tenant's code belong to the tenant; code that no sandbox
        # governs has no tenant and opens no factory scope, the common path (qore#8966)
        *hash<TenantBuildScope> saved_scope;
        bool scoped = SandboxManager::isSandboxed()
            && DataProviderSandboxState::openFactoryScope(\saved_scope);
        on_exit if (scoped) {
            DataProviderSandboxState::closeTenantBuildScope(saved_scope);
        }
        bool toplevel = !rctx;
        if (toplevel) {
            rctx = <TypeRestoreState>{"graph": info.type_graph};
        }
        on_exit if (toplevel) {
            remove rctx;
        }
        return AbstractDataProviderType::getRestored(info);
    }

    #! Restores a type from a type graph description
    /** @param graph a type graph description, as returned by getInfoGraph()

        @return the type of the description; each type of its type table is restored once, every reference to it,
        including a recursive one, is that type, and the time and memory restoring takes are proportional to the
        number of types in the graph

        @throw TYPE-ARG-ERROR the description refers to a type that is not in its type table, or a description cannot
        be restored (see get(hash<DataTypeInfo>)), or the types refer to each other in more than 256 levels

        @par Example:
        @code{.py}
hash<DataTypeGraphInfo> graph = type.getInfoGraph();
AbstractDataProviderType restored = AbstractDataProviderType::getFromGraph(graph);
        @endcode

        @since DataProvider 3.11
        @since DataProvider 3.49 the levels of references have a limit
    */
    static AbstractDataProviderType getFromGraph(hash<DataTypeGraphInfo> graph) {
        # the types that the factory creates for the tenant's code belong to the tenant; code that no sandbox
        # governs has no tenant and opens no factory scope, the common path (qore#8966)
        *hash<TenantBuildScope> saved_scope;
        bool scoped = SandboxManager::isSandboxed()
            && DataProviderSandboxState::openFactoryScope(\saved_scope);
        on_exit if (scoped) {
            DataProviderSandboxState::closeTenantBuildScope(saved_scope);
        }
        *hash<TypeRestoreState> saved = remove rctx;
        on_exit {
            rctx = saved;
        }
        rctx = <TypeRestoreState>{"graph": graph.types};
        return AbstractDataProviderType::getRestored(graph.type);
    }

    #! Restores a type from its description in the restoration in progress, once per unique key
    private static AbstractDataProviderType getRestored(hash<DataTypeInfo> info) {
        *string key = info.unique_key.val() ? info.unique_key : NOTHING;
        # a key is only reused with the same name, so that a description reusing keys for other types is not misread;
        # a type whose parts are being restored, which may not have its name yet, is the type its key refers to
        if (key && (*AbstractDataProviderType t = rctx.types{key})
                && (rctx.pending{key} || t.getName() == info.name)) {
            return t;
        }
        # the name of a type can be another one than that of its description, ex: that of a union
        if (key && (*AbstractDataProviderType t = rctx.named{key}{info.name ?? ""})) {
            return t;
        }
        *hash<DataTypeInfo> entry;
        if (info.type_ref) {
            if (*AbstractDataProviderType t = rctx.entries{info.type_ref}) {
                return t;
            }
            entry = rctx.graph{info.type_ref};
            if (!entry) {
                throw "TYPE-ARG-ERROR", sprintf("type %y refers to type %y, which is not in the type table of a type "
                    "graph description; a reference is restored by AbstractDataProviderType::getFromGraph()",
                    info.name, info.type_ref);
            }
            # a reference and the type that it leads to are one level
            if (!entry.type_ref) {
                return rctx.entries{info.type_ref} = AbstractDataProviderType::getRestored(entry);
            }
        }
        if (rctx.depth >= Priv::MaxDescriptionLevels) {
            throw "TYPE-ARG-ERROR", sprintf("the description of type %y is nested too deeply; a description can have at "
                "most %d levels", Priv::get_type_text_shown(info.name ?? ""), Priv::MaxDescriptionLevels);
        }
        ++rctx.depth;
        on_exit --rctx.depth;
        if (entry) {
            return rctx.entries{info.type_ref} = AbstractDataProviderType::getRestored(entry);
        }
        bool shared;
        bool done;
        AbstractDataProviderType rv = AbstractDataProviderType::getFromInfo(info, key, \shared, \done);
        if (!done) {
            # restored types may be shared, so constraints are set on a copy
            if (info.constraints) {
                rv = rv.copyWithConstraints(info.constraints);
                shared = False;
            }
            # the described path is kept when it is not registered here; see DataProviderPresentation
            if (info.path && rv.getPath() != info.path) {
                if (shared) {
                    rv = rv.copy();
                }
                rv.setPath(info.path);
            }
        }
        if (key) {
            rctx.types{key} = rv;
            rctx.named{key}{info.name ?? ""} = rv;
        }
        return rv;
    }

    #! Returns an appropriate object for the given type description, without its validation constraints
    /** @param info the description of the type
        @param key the unique key of the description, under which a type with fields is known before its fields are
        restored
        @param shared set to @ref True if the type returned is shared, so that it is copied before it is changed
        @param done set to @ref True if the constraints and path of the description are set on the type returned

        @return a type for the description, which may be shared

        @since DataProvider 3.8
    */
    private static AbstractDataProviderType getFromInfo(hash<DataTypeInfo> info, *string key, reference<bool> shared,
            reference<bool> done) {
        if (info.path) {
            # the path identifies the type registered in this process, which keeps the custom behavior of the
            # original type's class; a path registered only where its app is loaded is not known here, and the type
            # is then restored from the structure the description also holds
            *AbstractDataProviderType rv = DataProvider::getTypeCache().lookupTypeFromPath(info.path);
            if (rv) {
                shared = True;
                done = True;
                return rv;
            }
            if (!info.name && !info.base_type) {
                throw "TYPE-ARG-ERROR", sprintf("Cannot find any type with path %y, and the description has no "
                    "structure to restore it from", info.path);
            }
        }
        # what the type is made of is not known, so it must not be taken for a type without fields
        if (info.shortened) {
            throw "TYPE-ARG-ERROR", sprintf("type %y cannot be restored from its description, which is shortened: it "
                "does not say what the type is made of", Priv::get_type_text_shown(info.name ?? ""));
        }
        # class-backed named types (e.g. "file", "email") are identified by their name, even when their description
        # also lists fields
        if (*AbstractDataProviderType adt = AbstractDataProviderType::getNamedClassBackedType(info, \shared)) {
            return adt;
        }
        hash<auto> attr = info{"display_name", "short_desc", "desc"};
        if (info.union_types) {
            # the union is complete except for its alternatives before they are restored, and it is known by its key,
            # so that an alternative that refers back to it, through other types, refers to the union itself; each
            # alternative's description restores its own nullability, from which the union's is derived
            AbstractDataProviderType provisional = AbstractDataProviderTypeMap."auto";
            QoreUnionDataType rv((provisional, provisional), attr ? cast<hash<NameDescInfo>>(attr) : NOTHING);
            if (info.constraints) {
                rv.setTypeConstraints(info.constraints);
            }
            if (info.path) {
                rv.setPath(info.path);
            }
            done = True;
            if (key) {
                rctx.types{key} = rv;
                rctx.pending{key} = True;
            }
            on_exit if (key) {
                remove rctx.pending{key};
            }
            rv.setUnionTypes(map Priv::get_data_type($1), info.union_types);
            return rv;
        }
        # a hash type is restored by its name and description when the name is not a Qore type, even if it has no
        # fields; the name is only read as the name of a Qore type if nothing else describes the type
        if (!info.fields && info.base_type == "hash" && info.default_field_type_info) {
            Priv::check_composite_name(info.name);
        }
        if (info.fields || (info.base_type == "hash" && (info.default_field_type_info
                || !AbstractDataProviderType::isQoreTypeName(info.name)))) {
            hash<string, AbstractDataField> no_fields = {};
            HashDataType rv(info.mandatory ? AutoHashType : AutoHashOrNothingType, info.name, no_fields,
                info.options, info.tags, info.default_value, attr ? cast<hash<NameDescInfo>>(attr) : NOTHING);
            # the type is complete except for its fields before they are restored, and it is known by its key, so
            # that a field that refers back to it, directly or through other types, is the type itself
            if (info.constraints) {
                rv.setTypeConstraints(info.constraints);
            }
            if (info.path) {
                rv.setPath(info.path);
            }
            done = True;
            if (key) {
                rctx.types{key} = rv;
                rctx.pending{key} = True;
            }
            on_exit if (key) {
                remove rctx.pending{key};
            }
            rv.setFields(AbstractDataProviderType::getDataFields(info.fields ?? {}));
            rv.setOptionalMembers(info.fields);
            AbstractDataProviderType::setHashDataTypeInfo(rv, info);
            if (!info.mandatory && info.options."qore.no_null") {
                rv.refuseNull();
            }
            return rv;
        }
        if ((info.base_type == "list" || info.name =~ /^.?list</) && info.element_type) {
            # the name of a list is made of the name of its element type and is not read, except below
            Priv::check_composite_name(info.name);
            *hash<NameDescInfo> name_desc = attr ? cast<hash<NameDescInfo>>(attr) : NOTHING;
            # like a soft scalar type, a soft list converts a single element to a list, so restoring it as a plain
            # list would reject values the original type accepts; a description written by an earlier version only
            # says so with the type's name
            bool soft = exists info.soft_list ? info.soft_list : (info.name =~ /^\*?softlist</);
            # a mandatory soft list type that accepts no value is a Qore soft list type, which converts no value to an
            # empty list; it is restored as get(Type) returns it.  A name that is too long to be read is not an error,
            # as the element type is described: the list is restored from it, and then it does not accept no value
            if (soft && info.mandatory && inlist("nothing", info.types_accepted)
                    && info.name.size() <= Priv::MaxTypeTextSize
                    && AbstractDataProviderType::isQoreTypeName(info.name)) {
                AbstractDataProviderType rv = Priv::get_data_type(new Type(info.name), info.options,
                    info.tags, info.default_value, name_desc);
                return AbstractDataProviderType::setDataTypeInfo(rv, info);
            }
            # the list is complete except for its element type before the element type is restored, and it is known
            # by its key, so that an element type that refers back to it, through other types, refers to the list
            # itself
            AbstractDataProviderType provisional = AbstractDataProviderTypeMap."auto";
            ListDataType rv = soft
                ? new SoftListDataType(info.name, provisional, !info.mandatory, info.options, info.tags,
                    info.default_value, name_desc)
                : new ListDataType(info.name, provisional, !info.mandatory, info.options, info.tags,
                    info.default_value, name_desc);
            if (info.constraints) {
                rv.setTypeConstraints(info.constraints);
            }
            if (info.path) {
                rv.setPath(info.path);
            }
            done = True;
            if (key) {
                rctx.types{key} = rv;
                rctx.pending{key} = True;
            }
            on_exit if (key) {
                remove rctx.pending{key};
            }
            rv.updateElementType(Priv::get_data_type(info.element_type), True);
            if (!info.mandatory && info.options."qore.no_null") {
                rv.refuseNull();
            }
            return rv;
        }
        # from here on, the name is read as the name of a Qore type
        if (info.name) {
            Priv::check_type_text(info.name);
        }
        *Type t = DataTypeMap{info.name};
        # the map has aliases (e.g. "any" for "auto"); the type named by the description is restored under that name
        # the type is in a variable that always has a type; see Priv::assign_type_value()
        Type mapped = t ?? AutoType;
        if (t && mapped.getName() != info.name) {
            try {
                Type named(info.name);
                if (named.getName() == info.name) {
                    t = named;
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        if (!t && info.name) {
            try {
                t = new Type(info.name);
            } catch (hash<ExceptionInfo> ex) {
                # named schema types are not necessarily Qore type names
            }
        }
        # a type named otherwise than any Qore type keeps its name
        *hash<auto> name_attr;
        if (!t) {
            # an object type of a class that cannot be resolved here
            if (*list<*string> m = (info.name =~ x/^(\*)?object<(.+)>$/)) {
                return new ObjectClassNameDataType(m[1], exists m[0], info.options, info.tags,
                    attr ? cast<hash<NameDescInfo>>(attr) : NOTHING);
            }
            # a type whose name and base type are known only in the program defining it, such as a type based on a
            # custom Qore type, or a scalar type named for what it holds, is restored from the value type it returns
            # and the values it accepts, so that a soft type stays soft
            t = AbstractDataProviderType::getValueTypeFromInfo(info) ?? DataTypeMap{info.base_type};
            if (t && info.name) {
                name_attr = {
                    "name": info.name,
                    "display_name": info.display_name ?? info.name,
                    "short_desc": info.short_desc,
                    "desc": info.desc ?? info.short_desc ?? info.name,
                };
            }
        }
        if (t) {
            *hash<NameDescInfo> name_desc = name_attr
                ? cast<hash<NameDescInfo>>(name_attr)
                : (attr ? cast<hash<NameDescInfo>>(attr) : NOTHING);
            # options apply to the mandatory type (an "or nothing" type supports none), so a type with options and
            # its "or nothing" equivalent are created from the mandatory type, like the original
            if (info.options && !info.mandatory && info.name =~ /^\*/
                    && (*Type mandatory_type = DataTypeMap{info.name.substr(1)})) {
                AbstractDataProviderType rv = Priv::get_data_type(mandatory_type, info.options, info.tags,
                    info.default_value, name_desc);
                return AbstractDataProviderType::setDataTypeInfo(rv.getOrNothingType(), info);
            }
            AbstractDataProviderType rv = Priv::get_data_type(t, info.options, info.tags, info.default_value,
                name_desc);
            return AbstractDataProviderType::setDataTypeInfo(rv, info);
        }

        throw "TYPE-ERROR", sprintf("No match for type: %y", info);
    }

    #! Returns the shared class-backed type of a description's name, or a copy of it with the described options
    /** Class-backed named types (e.g. \c "file", \c "email") are not Qore reflection types; the name (\c "email" vs
        \c "*email") already encodes nullability
    */
    private static *AbstractDataProviderType getNamedClassBackedType(hash<DataTypeInfo> info,
            reference<bool> shared) {
        *AbstractDataProviderType adt = NamedClassBackedTypeMap{info.name};
        if (!adt) {
            return;
        }
        if (!info.options) {
            shared = True;
            return adt;
        }
        AbstractDataProviderType rv = adt.copy();
        rv.setOptions(info.options);
        if (info.options."qore.no_null" && rv.isOrNothingType()) {
            rv.refuseNull();
        }
        return rv;
    }

    #! Returns the Qore type for a description from the value type it returns and the values it accepts
    /** @param info the type description

        @return the Qore type returning the single value type the description returns, as a soft type if it also
        accepts values of other types; @ref nothing if the description returns more than one value type or one that
        is not a Qore type

        @since DataProvider 3.8
    */
    private static *Type getValueTypeFromInfo(hash<DataTypeInfo> info) {
        # a description need not have any accepted or returned types
        list<string> returned = info.types_returned
            ? (select info.types_returned, $1 != "nothing" && $1 != "null")
            : ();
        # the names of a type and its aliases (e.g. "int" and "integer") are one value type
        hash<string, bool> value_types = {};
        foreach string name in (returned) {
            *Type t = DataTypeMap{name};
            if (!t) {
                return;
            }
            # a variable that always has a type; see Priv::assign_type_value()
            Type mapped = t;
            value_types{mapped.getName()} = True;
        }
        if (value_types.size() != 1) {
            return;
        }
        string value_type = value_types.firstKey();
        # the type converts values if it accepts more than the value type and its aliases (e.g. "char" for "string")
        Type mapped_type = DataTypeMap{value_type};
        hash<string, bool> accepted = mapped_type.getAcceptTypeHash();
        bool converts = (select info.types_accepted,
            !accepted{$1} && $1 != "nothing" && $1 != "null").size() > 0;
        if (converts && (*string soft_name = OptimalQoreSoftDataTypeMap{value_type})) {
            return DataTypeMap{soft_name} ?? new Type(soft_name);
        }
        return DataTypeMap{value_type};
    }

    #! Returns True if the given name is a Qore type name
    /** @param name the name to check

        @return @ref True if @a name is a Qore type name

        @throw UNKNOWN-TYPE the name has more than 4096 bytes

        @since DataProvider 3.8
    */
    private static bool isQoreTypeName(string name) {
        if (DataTypeMap{name}) {
            return True;
        }
        Priv::check_type_text(name);
        try {
            Type t(name);
            return True;
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
    }

    #! Restores data fields from serialized field descriptions
    /** @param fields serialized field descriptions

        @return restored data fields keyed by field name

        @since DataProvider 3.5.1
    */
    private static hash<string, AbstractDataField> getDataFields(hash<string, hash<DataFieldInfo>> fields) {
        return map {$1.key: AbstractDataProviderType::getDataField($1.value + {"name": $1.value.name ?? $1.key})},
            fields.pairIterator();
    }

    #! Restores a data field from its serialized description
    /** The field gives the example that its description gives, and none if the description gives none
        (@ref DataProvider::DescribedDataField "DescribedDataField").  An example value is presentation metadata; one
        that the restored field does not accept, such as a generated example in a description written by an earlier
        version, is dropped rather than failing the restoration of the whole type

        @param field the serialized field description

        @return the restored data field

        @since DataProvider 3.8
        @since DataProvider 3.11 the field gives the example that its description gives
    */
    private static AbstractDataField getDataField(hash<auto> field) {
        # the type is restored once, before the example is checked: an error in the type is always raised, and only an
        # example that the restored type refuses is left out
        if (field.type instanceof hash<DataTypeInfo>) {
            field = field + {"type": Priv::get_data_type(field.type)};
        }
        # it belongs to the type, which reads it from the description; see HashDataType::setOptionalMembers()
        if (field.attr.hasKey(Priv::OptionalMember)) {
            field.attr = Priv::get_described_attributes(field.attr);
        }
        try {
            return new DescribedDataField(field);
        } catch (hash<ExceptionInfo> ex) {
            if (!exists field.example_value) {
                rethrow;
            }
        }
        remove field.example_value;
        return new DescribedDataField(field);
    }

    #! Applies common serialized data type metadata to a restored type
    /** @param rv the restored data provider type
        @param info the serialized type description

        @return the restored type with common metadata applied

        @since DataProvider 3.5.1
    */
    private static AbstractDataProviderType setDataTypeInfo(AbstractDataProviderType rv, hash<DataTypeInfo> info) {
        if (!info.mandatory && !rv.isOrNothingType()) {
            rv = rv.getOrNothingType();
        }
        if (info.default_field_type_info && (rv instanceof HashDataType)) {
            HashDataType hdt = cast<HashDataType>(rv);
            if (!hdt.getDefaultOtherFieldType()) {
                hdt.setDefaultOtherFieldType(Priv::get_data_type(info.default_field_type_info));
            }
        }
        if (info.required_groups && (rv instanceof HashDataType)) {
            cast<HashDataType>(rv).setRequiredGroups(info.required_groups);
        }
        return rv;
    }

    #! Applies hash-specific serialized type metadata to a restored hash type
    /** @param rv the restored hash data provider type
        @param info the serialized type description

        @since DataProvider 3.5.1
    */
    private static setHashDataTypeInfo(HashDataType rv, hash<DataTypeInfo> info) {
        # a hash type without fields accepts any other fields by default, so an absent default is restored as none
        rv.setDefaultOtherFieldType(info.default_field_type_info
            ? Priv::get_data_type(info.default_field_type_info)
            : NOTHING);
        if (info.required_groups) {
            rv.setRequiredGroups(info.required_groups);
        }
    }

    #! Makes a change of the options of the type; a type that is a shared object shares or checks the values set
    /** A type that is a shared object is shared by every caller of a registry that published it, such as the
        process-wide type cache: the values given are checked before the change, so that no other caller can get an
        object that is not frozen from the type meanwhile (the immutable builtin objects among them, a
        @ref Qore::TimeZone "TimeZone", a @ref Qore::Regex "Regex", a @ref Qore::Type "Type" or a
        \c TypedHash, are shared first); after the change, the immutable values that
        the options hold are shared (see shareHeldValues()), and the change is refused, and the options restored, if
        they reach an object that is not frozen (a value that the change converted), which every caller of the registry
        would share (qore#8992)

        @param change the code that changes the options
        @param values the values that \a change sets

        @throw SANDBOX-REGISTRATION-ERROR the type is a shared object, and the values given, or its options after the
        change, reach an object that is not frozen (an object that the caller cannot share, or that no override of
        shareHeldValues() shares); the options are not changed, or are restored

        @since DataProvider 3.28
    */
    private changeOptions(code change, auto values) {
        if (!SandboxManager::isSharedObject(self)) {
            change();
            return;
        }
        if (SandboxManager::canShareObjects()) {
            Priv::share_immutable_values(values);
        }
        # refused before the change: no other caller of a registry that published the type can then get an object
        # that is not frozen from it, also not before the options are restored (qore#8992)
        SandboxManager::checkPublishedObjects((values,));
        # the options member has no value until an option is set
        *hash<auto> old_options = options;
        *hash<auto> old_state = getOptionState();
        try {
            change();
            if (SandboxManager::canShareObjects()) {
                sharePatternRegex();
                shareHeldValues();
            }
            SandboxManager::checkPublishedObjects(options);
        } catch (hash<ExceptionInfo> ex) {
            if (exists old_options) {
                options = old_options;
            } else {
                remove options;
            }
            restoreOptionState(old_state);
            rethrow;
        }
    }

    #! Returns what the type derives from its options and changes with them; the base class method returns nothing
    /** @return the values that restoreOptionState() needs if a change of the options is refused (qore#10352)

        @since DataProvider 3.66
    */
    private *hash<auto> getOptionState() {
    }

    #! Restores what getOptionState() returned; the base class method does nothing
    /** @param state the value returned by getOptionState() before the change

        @since DataProvider 3.66
    */
    private restoreOptionState(*hash<auto> state) {
    }

    #! sets the given option without any validation of the option
    private setOptionIntern(string opt, auto value) {
        options{opt} = value;
    }

    #! Makes the type refuse @ref null; the base class method does nothing
    /** @since DataProvider 3.64
    */
    private refuseNull() {
    }

    #! Returns a list of allowed value entries for all field names in the given type
    /** Recursively walks the type's fields, building field paths for nested hash fields.

        Each value is the field path of the field, as processors and field references read it: the keys of the path
        joined with dots, each key escaped with
        @ref DataProvider::AbstractDataProvider::escapeFieldPathKey() "AbstractDataProvider::escapeFieldPathKey()", so a field whose name has a dot is one key (the field
        \c Unit.Price is the value <tt>Unit\\.Price</tt>).  The display name is the names of the path joined with
        dots, as they are written (\c Unit.Price).

        A type that more than one field refers to is listed again below each of them.  At most 10,000 fields are
        listed: the fields of \a type are always listed, and the fields of the types below it are listed level by
        level, as long as all the fields of a level are within the limit, and at most 64 levels with that of the fields
        of \a type.  The fields of the levels after that are not in the list, which does not say that there are any.

        @param type the data provider type to enumerate fields from
        @param prefix the field path of the type in the record (empty for top-level)
        @param visited a set of type unique IDs already visited (to guard against circular types)
        @param display_prefix the display name of the type in the record (empty for top-level)

        @return a list of AllowedValueInfo hashes with field paths as values

        @since %DataProvider 3.4
        @since %DataProvider 3.11 the value is the field path with the keys escaped, and \c display_prefix was added
    */
    static list<hash<AllowedValueInfo>> getFieldNamesAsAllowedValues(AbstractDataProviderType type,
            string prefix = "", *hash<string, bool> visited, string display_prefix = "") {
        *hash<string, AbstractDataField> fields = type.getFields();
        if (!fields) {
            return ();
        }
        # a hashdecl that refers to itself has a new type object at each reference
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        string uid = Priv::get_described_identity(type);
        if (visited{uid}) {
            return ();
        }
        visited{uid} = True;
        # the fields are read level by level, to find the levels that are within the limit, and listed afterwards with
        # the fields of a type directly after the field that has the type
        list<hash<Priv::FieldNameGroup>> level = (<Priv::FieldNameGroup>{
            "fields": fields,
            "visited": visited,
            "path": prefix,
            "display_path": display_prefix,
        },);
        list<list<hash<Priv::FieldNameEntry>>> groups = ();
        int count = fields.size();
        for (int levels = 0; level && levels < Priv::MaxFieldNameLevels; ++levels) {
            list<hash<Priv::FieldNameGroup>> next_level = ();
            # the index of the first group of the next level
            int first = groups.size() + level.size();
            foreach hash<Priv::FieldNameGroup> group in (level) {
                hash<Priv::FieldNameEntries> h = Priv::get_field_name_entries(group, first + next_level.size(),
                    count);
                push groups, h.entries;
                next_level += h.next_level;
                count = h.count;
            }
            if (count > Priv::MaxFieldNames) {
                # the next level is over the limit
                break;
            }
            level = next_level;
        }
        return Priv::get_field_names(groups, 0);
    }
}
}

namespace Priv {
#! The greatest number of fields that getFieldNamesAsAllowedValues() lists
/** The fields of the type itself are counted, and they are listed also if there are more of them
*/
const int MaxFieldNames = 10000;

#! The greatest number of levels of fields that getFieldNamesAsAllowedValues() lists, with the fields of the type itself
/** It limits the length of the paths and the number of the types on a path, which are kept for each type
*/
const int MaxFieldNameLevels = 64;

#! The fields of a type on one path to it, for getFieldNamesAsAllowedValues()
hashdecl FieldNameGroup {
    #! The fields
    hash<string, AbstractDataField> fields;

    #! The identities of the type and of the types on the path to it
    hash<string, bool> visited;

    #! The field path of the type; empty for the outermost type without a prefix
    string path;

    #! The display name of the type
    string display_path;
}

#! A field listed by getFieldNamesAsAllowedValues()
hashdecl FieldNameEntry {
    #! The entry of the list
    hash<AllowedValueInfo> info;

    #! The index of the group with the fields of the type of the field, if it has any that are not on the path to it
    *int group;
}

#! What get_field_name_entries() returns
hashdecl FieldNameEntries {
    #! The entries of the fields
    list<hash<FieldNameEntry>> entries;

    #! The groups of the next level: the fields of the types of the fields
    list<hash<FieldNameGroup>> next_level;

    #! The number of fields listed, with those of the next level
    int count;
}

#! Returns the entries of the fields of a type and the groups that they add to the next level
/** @param group the fields
    @param first the index that the first group added to the next level will have
    @param count the number of fields listed, with those of the next level that were counted before

    @return the entries, the groups and the new number of fields, which is over the limit if the next level is; no more
    fields are counted and no more groups are made then
*/
hash<FieldNameEntries> sub get_field_name_entries(hash<FieldNameGroup> group, int first, int count) {
    list<hash<FieldNameEntry>> entries = ();
    list<hash<FieldNameGroup>> next_level = ();
    foreach hash<auto> i in (group.fields.pairIterator()) {
        string key = AbstractDataProvider::escapeFieldPathKey(i.key);
        string full_name = group.path != "" ? group.path + "." + key : key;
        string display_name = group.display_path != "" ? group.display_path + "." + i.key : i.key;
        AbstractDataProviderType field_type = i.value.getType();
        hash<FieldNameEntry> entry = <FieldNameEntry>{
            "info": <AllowedValueInfo>{
                "value": full_name,
                "display_name": display_name,
                "desc": sprintf("field '%s' (%s)", display_name, field_type.getName()),
            },
        };
        # the fields of hash types are listed for dot-notation access
        if (count <= MaxFieldNames && field_type.getBaseTypeCode() == NT_HASH) {
            if (*hash<string, AbstractDataField> fields = field_type.getFields()) {
                string uid = get_described_identity(field_type);
                if (!group.visited{uid}) {
                    count += fields.size();
                    if (count <= MaxFieldNames) {
                        entry.group = first + next_level.size();
                        hash<string, bool> visited = group.visited;
                        visited{uid} = True;
                        push next_level, <FieldNameGroup>{
                            "fields": fields,
                            "visited": visited,
                            "path": full_name,
                            "display_path": display_name,
                        };
                    }
                }
            }
        }
        push entries, entry;
    }
    return <FieldNameEntries>{
        "entries": entries,
        "next_level": next_level,
        "count": count,
    };
}

#! Returns the list for a group: each entry is followed by the entries of the type of the field
/** @param groups the groups of all levels that are listed; a field can have the index of a group after them
    @param index the index of the group
*/
list<hash<AllowedValueInfo>> sub get_field_names(list<list<hash<FieldNameEntry>>> groups, int index) {
    list<hash<AllowedValueInfo>> rv = ();
    foreach hash<FieldNameEntry> entry in (groups[index]) {
        push rv, entry.info;
        if (exists entry.group && entry.group < groups.size()) {
            rv += get_field_names(groups, entry.group);
        }
    }
    return rv;
}

#! The longest text of a type that is read, in bytes
/** The type of a value can have 64 levels of lists and hashes, which need 832 bytes as
    <tt>hash\<string, ...\></tt>
*/
const int MaxTypeTextSize = 4096;

#! The most alternatives of a union that is read from a text
/** The comparison of two unions compares each alternative of one with those of the other.  A union that is made from a
    list of alternatives can have more
*/
const int MaxTypeTextAlternatives = 128;

#! The most levels of descriptions in each other that are restored
/** The type of a value can have 64 levels of lists and hashes, each of which can be described as an alternative
    of a union, so that the description of such a type has 128 levels at most; types that refer to each other
    can be described more deeply
*/
const int MaxDescriptionLevels = 256;

#! Raises an exception if the text of a type is too long to be read
sub check_type_text(string typename) {
    # the size is in bytes and known without reading the text
    if (typename.size() > MaxTypeTextSize) {
        throw "UNKNOWN-TYPE", sprintf("cannot resolve %y to any known type: it is too long; it can have at most %d "
            "bytes", get_type_text_shown(typename), MaxTypeTextSize);
    }
}

#! The longest name of a union, in bytes
/** Each union in a union adds the names of all its alternatives to the name, however short their description is
*/
const int MaxUnionNameSize = 16384;

#! The longest name of a list with a described element type or of a hash type with described other fields, in bytes
/** Such a name is made of the name of the other type; it can have the longest name of a union in it, and 16 bytes for
    each level of descriptions around it, such as <tt>*softlist\<...\></tt>
*/
const int MaxCompositeNameSize = MaxUnionNameSize + 16 * MaxDescriptionLevels;

#! Raises an exception if the name of a type that is made of the name of another type is too long
sub check_composite_name(*string name) {
    if (name.size() > MaxCompositeNameSize) {
        throw "UNKNOWN-TYPE", sprintf("the name of type %y is too long; it can have at most %d bytes",
            get_type_text_shown(name), MaxCompositeNameSize);
    }
}

#! Returns the name of a union with the given names of its alternatives
string sub join_type_names(list<string> names) {
    # the size is known before the names are joined
    int size = names.size() - 1;
    foreach string name in (names) {
        size += name.size();
        if (size > MaxUnionNameSize) {
            throw "UNKNOWN-TYPE", sprintf("cannot use a union that starts with type %y: its name is too long; it can "
                "have at most %d bytes", get_type_text_shown(names[0]), MaxUnionNameSize);
        }
    }
    return names.join("|");
}

#! Returns the text of a type as errors show it
string sub get_type_text_shown(string typename) {
    return typename.size() > 200 ? typename.substr(0, 200) + "..." : typename;
}

#! Runs a write of a cache of an object of the module that is not shared (no update scope)
/** For a registered object that is not shared, the write is checked as a change of a registered object (qore#8934):
    code that a sandbox governs cannot store an object that no registration accepted, and code under an isolation
    domain cannot change the object at all.  A cache only saves work, so a write that these checks refuse is skipped:
    the caller uses what it computed, which is not kept, and its read does not fail

    Every \c SANDBOX-REGISTRATION-ERROR that \a write raises is taken as such a refusal: \a write must therefore only
    assign members of \a obj (as every caller's closure does), and never call other code, whose own
    \c SANDBOX-REGISTRATION-ERROR would be taken as a refused write and skipped

    @param obj the object whose cache is written
    @param write the write: assignments of members of \a obj only

    @return @ref True if the write was made, @ref False if the checks of a registered object refused it
*/
bool sub write_unshared_cache(object obj, code write) {
    if (!SandboxManager::isRegisteredObject(obj)) {
        write();
        return True;
    }
    try {
        write();
        return True;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "SANDBOX-REGISTRATION-ERROR") {
            return False;
        }
        rethrow;
    }
}

#! Recursive info map: the identity of the type (see get_described_identity()) -> the unique key of its description
thread_local hash<string, string> rimap;

#! Memoizes type info for the duration of a single getInfo() traversal, keyed by type object identity
/** Without this, a type object shared by multiple parents in a type DAG is re-expanded once per path, which is
    exponential in the depth of the graph

    It is removed by the outermost call, with \c iroot, so that it is kept for all alternatives of a union.  A union
    has two entries: the description that the base method makes, and the finished one (see get_finished_key())
*/
thread_local hash<string, hash<DataTypeInfo>> imap;

#! What the unions that are alternatives of other unions returned, by the identity of the union
hashdecl UnionResults {
    #! The names returned by getBaseTypeName()
    hash<string, string> names = {};
    #! The flags returned by isOrNothingType()
    hash<string, bool> flags = {};
    #! The hashes returned by the methods that return type names or type codes, by the method and the identity
    hash<string, *hash<string, bool>> types = {};
}

#! The results of such unions in this thread
/** A union asks its alternatives for its names, codes and flags; without this, a union that several unions refer to is
    asked once on each path.  It is removed by the outermost call: a description, with \c iroot, or else the method that
    was called for the outermost union
*/
thread_local *hash<UnionResults> union_results;

#! The element types of such unions; removed by the outermost getElementType()
/** Not kept for a description, as an element type can be a new object at each call, which has its own description
*/
thread_local *hash<string, *AbstractDataProviderType> union_elements;

#! Counts cycle truncations during a getInfo() traversal, so that path-dependent results are not memoized
thread_local int itrunc;

#! The type whose description is being made in this thread, if any; the types described for it have one count
thread_local *AbstractDataProviderType iroot;

#! The number of type descriptions made for it, without those taken from the memo
thread_local int iwork;

#! The number of type descriptions that can still be made for several descriptions together, if they have a limit
/** Set by the code that makes the descriptions; it is negative when there are no more
*/
thread_local *int ileft;

#! The greatest number of type descriptions made for one description, without those taken from the memo
const int MaxTypeParts = 10000;

#! The error of a type whose description has more
const string TypeInfoLimitError = "DATA-TYPE-INFO-ERROR";

#! Counts a type description that is made
/** A type description taken from the memo costs nothing and is not counted.  A type graph describes each type once and
    has no limit

    @throw DATA-TYPE-INFO-ERROR the description needs too many type descriptions
*/
sub count_type_part() {
    if (tgraph) {
        return;
    }
    if (exists ileft && --ileft < 0) {
        throw TypeInfoLimitError, sprintf("type %s needs more type descriptions than can still be made for the types "
            "that are described together", AbstractDataProvider::getErrorName(iroot.getName()));
    }
    if (++iwork <= MaxTypeParts) {
        return;
    }
    throw TypeInfoLimitError, sprintf("type %s needs more than %d type descriptions to be described as a tree, as "
        "types that refer to each other are described again on each path to them; use getInfoGraph(), which describes "
        "each type once", AbstractDataProvider::getErrorName(iroot.getName()), MaxTypeParts);
}

#! Starts the count of the type descriptions if there is none in this thread
/** @param type the type that is described

    @return @ref True if the caller must remove \c iroot, \c imap, \c itrunc and \c union_results when it ends, without
    a call, as a call can fail at the stack limit
*/
bool sub open_type_parts(AbstractDataProviderType type) {
    if (iroot) {
        return False;
    }
    iwork = 0;
    iroot = type;
    return True;
}

#! Keeps the results of unions from now on if they are not kept yet in this thread
/** @return @ref True if the caller must remove \c union_results when it ends, without a call, as a call can fail at the
    stack limit; the outermost description removes them itself
*/
bool sub open_union_results() {
    if (exists union_results) {
        return False;
    }
    union_results = <UnionResults>{};
    return !iroot;
}

#! Returns the base type name of a union that is an alternative of another union, which is asked only once
string sub ask_union_name(AbstractDataProviderType type) {
    # the identity is never used again for another object, also after the object has been released
    string key = get_object_unique_hash(type);
    if (union_results && union_results.names.hasKey(key)) {
        return union_results.names{key};
    }
    string rv = type.getBaseTypeName();
    keep_union_results();
    union_results.names{key} = rv;
    return rv;
}

#! Returns if a union that is an alternative of another union accepts no value; the union is asked only once
bool sub ask_union_flag(AbstractDataProviderType type) {
    string key = get_object_unique_hash(type);
    if (union_results && union_results.flags.hasKey(key)) {
        return union_results.flags{key};
    }
    bool rv = type.isOrNothingType();
    keep_union_results();
    union_results.flags{key} = rv;
    return rv;
}

#! Returns the type names or type codes of a union that is an alternative of another union, which is asked only once
/** @param type the alternative
    @param method the name of the method; with \c "-simple" for the simple names of types

    @return the result of the method
*/
*hash<string, bool> sub ask_union_types(AbstractDataProviderType type, string method) {
    string key = method + ":" + get_object_unique_hash(type);
    if (union_results && union_results.types.hasKey(key)) {
        return union_results.types{key};
    }
    *hash<string, bool> rv;
    switch (method) {
        case "getDirectTypeHash": rv = type.getDirectTypeHash(); break;
        case "getValueTypeCodes": rv = type.getValueTypeCodes(); break;
        case "getAcceptTypeHash": rv = type.getAcceptTypeHash(); break;
        case "getAcceptTypeHash-simple": rv = type.getAcceptTypeHash(True); break;
        case "getReturnTypeHash": rv = type.getReturnTypeHash(); break;
        case "getReturnTypeHash-simple": rv = type.getReturnTypeHash(True); break;
        default: throw "TYPE-ERROR", sprintf("unknown method %y", method);
    }
    keep_union_results();
    union_results.types{key} = rv;
    return rv;
}

#! Makes the store for the results of unions again if a description that was made during a call has removed it
sub keep_union_results() {
    if (!exists union_results) {
        union_results = <UnionResults>{};
    }
}

#! Returns the element type of a union that is an alternative of another union, which is asked only once
*AbstractDataProviderType sub ask_union_element_type(AbstractDataProviderType type) {
    string key = get_object_unique_hash(type);
    if (union_elements && union_elements.hasKey(key)) {
        return union_elements{key};
    }
    *AbstractDataProviderType rv = type.getElementType();
    union_elements{key} = rv;
    return rv;
}

#! Returns the key of the finished description of a type that has more parts than the base method describes
/** The identities of types must be open; see open_type_identities()

    @param type the type that is described
    @param simple as given to getInfo()

    @return the key, or @ref nothing in a type graph description, in which such a type can be a reference
*/
*string sub get_finished_key(AbstractDataProviderType type, *bool simple) {
    if (!tgraph) {
        return get_described_identity(type) + (simple ? "-sf" : "-ff");
    }
}

#! The base type names of the base type codes, for a type whose name is not a Qore type name
const BaseTypeCodeNames = {
    NT_NOTHING: "nothing",
    NT_INT: "int",
    NT_FLOAT: "float",
    NT_STRING: "string",
    NT_DATE: "date",
    NT_BOOLEAN: "bool",
    NT_NULL: "NULL",
    NT_BINARY: "binary",
    NT_LIST: "list",
    NT_HASH: "hash",
    NT_OBJECT: "object",
    NT_NUMBER: "number",
};

#! A type of a type graph whose description is pending
hashdecl TypeGraphItem {
    #! The key of the type in the graph
    string key;
    #! The identity of the type
    string uh;
    #! The type
    AbstractDataProviderType type;
}

#! The state of the description of a type graph; see DataTypeGraphBuilder
hashdecl TypeGraphState {
    #! The key of each type in the graph, by identity; see get_described_identity()
    hash<string, string> key_map = {};
    #! The types referred to whose descriptions are pending
    list<hash<TypeGraphItem>> queue = ();
    #! The identity of the type being described, whose own description is not a reference
    *string build;
}

#! The state of a restoration; see AbstractDataProviderType::get(hash<DataTypeInfo>)
hashdecl TypeRestoreState {
    #! The types restored, by unique key
    hash<string, AbstractDataProviderType> types = {};
    #! The type table of the type graph description being restored, if any
    *hash<string, hash<DataTypeInfo>> graph;
    #! The unique keys of the types known by their keys while what they are made of is restored
    /** Such a type, a union in particular, whose name is made of the names of its alternatives, does not have its
        name yet
    */
    hash<string, bool> pending = {};
    #! unique key -> the name in the description -> the type restored
    hash<string, hash<string, AbstractDataProviderType>> named = {};
    #! key of the type table -> the type restored from the entry
    hash<string, AbstractDataProviderType> entries = {};
    #! The number of descriptions being restored, each of which is in the one before it
    int depth = 0;
}

#! The type graph being described in this thread, if any
thread_local *hash<TypeGraphState> tgraph;

#! The restoration in progress in this thread, if any
thread_local *hash<TypeRestoreState> rctx;

#! Returns a reference to a type in the type graph being described, adding the type to the graph if it is new
hash<DataTypeInfo> sub type_graph_reference(AbstractDataProviderType type, string uh, *bool simple) {
    *string key = tgraph.key_map{uh};
    if (!key) {
        key = tgraph.key_map{uh} = (tgraph.key_map.size() + 1).toString();
        push tgraph.queue, <TypeGraphItem>{"key": key, "uh": uh, "type": type};
    }
    return <DataTypeInfo>{
        "name": type.getName(),
        "display_name": type.getDisplayName(),
        "short_desc": type.getShortDescription(),
        "desc": type.getDesc(),
        "base_type": type.getBaseTypeName(),
        "mandatory": type.isMandatory(),
        "types_accepted": keys type.getAcceptTypeHash(simple),
        "types_returned": keys type.getReturnTypeHash(simple),
        "unique_key": key,
        "recursive": False,
        "type_ref": key,
    };
}

#! Returns a description of a type that does not say what the type is made of
/** @param type the type

    @return the description with \c shortened set
*/
hash<DataTypeInfo> sub get_shortened_info(AbstractDataProviderType type) {
    hash<DataTypeInfo> rv = <DataTypeInfo>{
        "name": type.getName(),
        "display_name": type.getDisplayName(),
        "short_desc": type.getShortDescription(),
        "desc": type.getDesc(),
        "base_type": type.getBaseTypeName(),
        "mandatory": type.isMandatory(),
        "types_accepted": keys type.getAcceptTypeHash(),
        "types_returned": keys type.getReturnTypeHash(),
        "unique_key": get_object_unique_hash(type),
        "recursive": False,
        # what a type is used for, such as an option that is not offered to every client
        "tags": type.getTags(),
        "shortened": True,
    };
    if (*string path = type.getPath()) {
        rv.path = path;
    }
    return rv;
}

#! The greatest number of type descriptions made for the types of one answer that describes several types
/** Half of them, as many as getInfo() makes for one description, can be used for the first type, and half of those
    that are left for each type after it
*/
const MaxAnswerTypes = 2 * MaxTypeParts;

#! Returns the description of one of several types of an answer, shortened if it needs too many type descriptions
/** Any other error is raised as it is

    @param type the type
    @param left the number of type descriptions that can still be made for the answer; those made for the type are
    taken off, also if its description is shortened.  The type can have half of them, so that a large type leaves some
    for the types after it, and always one, so that a type that refers to no other type is described completely
*/
hash<DataTypeInfo> sub get_answer_type_info(AbstractDataProviderType type, reference<int> left) {
    int allowed = max(left / 2, 1);
    *int outer = ileft;
    ileft = allowed;
    on_exit {
        # negative if a description was refused
        left -= allowed - max(ileft, 0);
        ileft = outer;
    }
    try {
        return type.getInfo();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != TypeInfoLimitError) {
            rethrow;
        }
    }
    return get_shortened_info(type);
}

#! Returns the description of an error with a text added to it
/** @param desc the description of the error, which is not always a string
    @param text the text to add
    @param nodesc the text to use if the error has no description

    @return the description with the text, or @ref nothing if it cannot be written as valid text
*/
*string sub get_error_text(auto desc, string text, string nodesc) {
    if (!exists desc) {
        return sprintf("%s (%s)", nodesc, text);
    }
    try {
        string rv = desc.typeCode() == NT_STRING
            ? sprintf("%s (%s)", desc, text)
            : sprintf("%y (%s)", desc, text);
        if (rv.isEncodingValid()) {
            return rv;
        }
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "ENCODING-CONVERSION-ERROR") {
            rethrow;
        }
    }
}

#! Returns the description of an error raised while a type or a field is described
/** The denial of a sandbox or policy is not changed; the error of the limit names the type that is described and what
    to use for it, so nothing is added to it, and nothing is added to a description that cannot be written as valid
    text

    @param ex the error
    @param what \c "type" or \c "field"
    @param type_name the name of the type
    @param more for a field, its name; for a type, more information

    @return the description to raise
*/
auto sub get_read_error_desc(hash<ExceptionInfo> ex, string what, string type_name, string more) {
    if (ex.err == TypeInfoLimitError || dp_is_sandbox_denial_error(ex.err)) {
        return ex.desc;
    }
    return get_error_text(ex.desc, sprintf("while reading %s %s %s", what,
        AbstractDataProvider::getErrorName(type_name),
        what == "field" ? AbstractDataProvider::getErrorName(more) : more),
        sprintf("the %s cannot be described", what)) ?? ex.desc;
}

#! Memoizes example values for the duration of a single getExampleValue() traversal
/** Keyed by type object identity and field name; without this, a type object shared by multiple parents in a type
    DAG has its example value rebuilt once per path, which is exponential in the depth of the graph
*/
thread_local hash<string, hash<auto!>> exmap;

#! Counts cycle truncations during a getExampleValue() traversal, so that path-dependent values are not memoized
thread_local int extrunc;

#! The number of values made and checked for examples in this thread since open_examples()
thread_local *int exmade;

#! The number of values at which the example being made in this thread is given up, if any
thread_local *int exlimit;

#! The most values that are made and checked for one example
const int MaxExampleValues = 10000;

#! The most values that are made and checked for all examples in one description of a type
const int MaxDescriptionExampleValues = 25000;

#! Starts the count of the values made for examples if there is none in this thread
/** @return @ref True if the caller must remove the count when it ends, without a call, as a call can fail at the stack
    limit
*/
bool sub open_examples() {
    if (exists exmade) {
        return False;
    }
    exmade = 0;
    return True;
}

#! An entry in the soft type conversion memo
hashdecl SoftTypeMemoInfo {
    #! The source type
    /** The memo is keyed by the identity of this type (get_described_identity()), which is never used again for
        another type during the conversion, also after the object has been released
    */
    AbstractDataProviderType src;

    #! The soft type created for \a src
    AbstractDataProviderType soft;
}

#! Memoizes soft types for the duration of a single getSoftType() conversion, keyed by source type object identity
/** Without this, a type object shared by more than one parent in a type DAG is converted once per path, which is
    exponential in the depth of the graph.  A composite type publishes its soft type here before converting its
    fields, so that a recursive edge back to it resolves to the same object instead of recursing forever.
*/
thread_local hash<string, hash<SoftTypeMemoInfo>> smap;

#! Publishes the soft type that HashDeclDataType makes for a type before the fields are converted
/** It is used for every type that only the declaration of the same hashdecl makes, as each member of the hashdecl gives
    a new type object; only for the module's own conversion: see AbstractDataProviderType::publishSoftType()
*/
sub publish_hashdecl_soft_type(HashDeclDataType src, HashDataType soft) {
    smap{get_described_identity(src)} = <SoftTypeMemoInfo>{
        "src": src,
        "soft": soft,
    };
}

#! Tracks the nesting depth of getSoftType() conversions, so that the memo is released by the outermost call
thread_local int sdepth;

#! If the outermost getSoftType() conversion opened the identities of types and so must remove them
thread_local bool soft_identities;

#! The "or nothing" types made in the conversion of a hashdecl type in progress, by the identity of the source type
/** See HashDeclDataType::getOrNothingType()
*/
thread_local *hash<string, AbstractDataProviderType> or_nothing_types;

#! True while a type or field is frozen for a type that is a shared object, or that the process-wide type cache gets
/** Then every type and field that it holds must be marked as a shared object (qore#7740); see freeze_for_shared()
*/
thread_local *bool _freeze_requires_marking;

#! The types and fields that the check of the current freeze for a shared type has seen; see check_held_shared()
thread_local *list<object> _freeze_checked;

#! The types whose types and fields are being frozen in this thread, by unique hash (qore#10289)
/** AbstractDataProviderType::freeze() checks each of them when all that it holds is frozen
*/
thread_local *hash<string, bool> _freezing;

#! Shares the immutable builtin objects of a value that a type that is a shared object is given (qore#8992)
/** A @ref Qore::TimeZone "TimeZone", a @ref Qore::Regex "Regex", a @ref Qore::Type "Type" and a
    \c TypedHash cannot be changed once created: a shared type shares them when it holds
    them (see AbstractDataProviderType::shareHeldValues()); those that \a value is, or that its lists and hashes hold,
    are shared before the value is checked.  Any other object is left as it is, and refuses the value if it is not
    frozen.  They are shared without being recorded as checked (SandboxManager::shareObject() with \c checked =
    \c False): an object of a subclass of one of these classes can hold members of its own, which the check that
    follows walks (qore#8992)
*/
sub share_immutable_values(auto value) {
    switch (value.typeCode()) {
        case NT_OBJECT:
            if (value instanceof TimeZone || value instanceof Regex || value instanceof Type
                || value instanceof TypedHash) {
                SandboxManager::shareObject(value, False);
            }
            break;
        case NT_LIST:
            map share_immutable_values($1), value;
            break;
        case NT_HASH:
            map share_immutable_values($1), value.iterator();
            break;
    }
}

#! Freezes a type or field that a shared type holds, or that the process-wide type cache gets
/** The type or field, and every type and field that it holds, also one that was frozen before, must be a shared
    object: one that sandboxed code created cannot be marked, as its methods run under that code's sandbox, and its
    creator could delete it from a type that every Program of the process uses (qore#7740).  The holders check it,
    not the members, whose methods a subclass of sandboxed code can override.

    @throw DATA-PROVIDER-REGISTRATION-DENIED the type or field, or a type or field that it holds, is not a shared
    object after it was frozen
*/
sub freeze_for_shared(object o) {
    *bool old = _freeze_requires_marking;
    *list<object> old_checked = _freeze_checked;
    _freeze_requires_marking = True;
    _freeze_checked = ();
    on_exit {
        _freeze_requires_marking = old;
        _freeze_checked = old_checked;
    }
    o.freeze();
    if (!SandboxManager::isSharedObject(o)) {
        refuse_unmarked_member(o instanceof DataProvider::AbstractDataField ? "data field" : "data type", o.getName());
    }
}

#! Raises an exception if a type or field that the shared type holds is not a shared object
/** With \a shallow, only the type's own types and fields are checked (each type that it holds checked its own when
    it was marked); otherwise, for the process-wide type cache, the whole graph of the type is checked once per freeze
    (see freeze_for_shared()), as a type that was frozen before can hold what was added before it was marked; a type
    whose types and fields are still being frozen (see _freezing) is left to its own check, which follows

    @throw DATA-PROVIDER-REGISTRATION-DENIED a type or field that the type holds is not a shared object
*/
sub check_held_shared(DataProvider::AbstractDataProviderType t, *bool shallow) {
    list<object> todo = (t,);
    while (todo) {
        object o = shift todo;
        if (o instanceof DataProvider::AbstractDataProviderType) {
            DataProvider::AbstractDataProviderType ot = o;
            if (!shallow) {
                if (_freezing && _freezing{get_object_unique_hash(ot)}) {
                    continue;
                }
                # objects compare by identity
                if (select _freeze_checked, $1 == ot) {
                    continue;
                }
                push _freeze_checked, ot;
            }
            foreach object held in (ot.getHeldTypesAndFields()) {
                if (!SandboxManager::isSharedObject(held)) {
                    refuse_unmarked_member(held instanceof DataProvider::AbstractDataField ? "data field" : "data type",
                        held.getName());
                }
                if (held instanceof DataProvider::AbstractDataField) {
                    DataProvider::AbstractDataProviderType ft = cast<DataProvider::AbstractDataField>(held).getType();
                    if (!SandboxManager::isSharedObject(ft)) {
                        refuse_unmarked_member("data type", ft.getName());
                    }
                    if (!shallow) {
                        push todo, ft;
                    }
                } else if (!shallow) {
                    push todo, held;
                }
            }
        }
    }
}

#! Refuses to share a type or field that the tenant of an isolation domain owns; see AbstractDataProviderType::freeze()
/** @throw DATA-PROVIDER-REGISTRATION-DENIED always
*/
sub refuse_tenant_owned_share(string what, string name) {
    throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("%s %y belongs to the tenant of an isolation domain, as it was "
        "created for code that the sandbox of an isolation domain governs: it cannot be shared by every Program of "
        "the process, such as in a process-wide cache, as its tenant could change it for every other caller", what,
        name);
}

#! Returns a type from a static factory of AbstractDataProviderType for the code of this module itself
/** No factory scope is opened for the call (see DataProviderSandboxState::openFactoryScope()): the type is created for
    this module's code, also where the immediate caller is the tenant's code, as in a method of an object that the
    tenant's code created; a scope that is open already stays in force (qore#8966).  Where no sandbox governs the
    calling code, the factory opens no scope anyway, and the thread-local flag is not set (the cost of the common
    path)
*/
AbstractDataProviderType sub get_data_type(Type type, *hash<auto> options, *hash<auto> tags, auto default_value,
        *hash<NameDescInfo> attr) {
    if (!SandboxManager::isSandboxed()) {
        return AbstractDataProviderType::get(type, options, tags, default_value, attr);
    }
    *bool old = _internal_factory_call;
    _internal_factory_call = True;
    on_exit {
        _internal_factory_call = old;
    }
    return AbstractDataProviderType::get(type, options, tags, default_value, attr);
}

#! Returns a type from a static factory of AbstractDataProviderType for the code of this module itself
/** See get_data_type(Type, *hash<auto>, *hash<auto>, auto, *hash<NameDescInfo>)
*/
AbstractDataProviderType sub get_data_type(string typename, *hash<auto> options) {
    if (!SandboxManager::isSandboxed()) {
        return AbstractDataProviderType::get(typename, options);
    }
    *bool old = _internal_factory_call;
    _internal_factory_call = True;
    on_exit {
        _internal_factory_call = old;
    }
    return AbstractDataProviderType::get(typename, options);
}

#! Returns a type restored from its description by a static factory of AbstractDataProviderType for the code of this module itself
/** See get_data_type(Type, *hash<auto>, *hash<auto>, auto, *hash<NameDescInfo>)
*/
AbstractDataProviderType sub get_data_type(hash<DataTypeInfo> info) {
    if (!SandboxManager::isSandboxed()) {
        return AbstractDataProviderType::get(info);
    }
    *bool old = _internal_factory_call;
    _internal_factory_call = True;
    on_exit {
        _internal_factory_call = old;
    }
    return AbstractDataProviderType::get(info);
}

#! Raises the error of a type or field that is not a shared object, which a shared type cannot hold
sub refuse_unmarked_member(string what, string name) {
    throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("%s %y cannot be marked as a shared object, as code that a "
        "sandbox governs created it, or the sandbox of the calling code cannot be resolved: it cannot be held by a "
        "type that every Program of the process shares, such as one in the process-wide type cache", what, name);
}
}
