# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreDataType class definition

/* QoreDataType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! Display name and description info (without name field)
/** @since %DataProvider 3.1
*/
public hashdecl DisplayDescInfo {
    #! The display name
    string display_name;

    #! The short plain-text description
    *string short_desc;

    #! The markdown description
    string desc;
}

#! Name and description info
public hashdecl NameDescInfo inherits DisplayDescInfo {
    #! The name of the type
    string name;
}

#! Type info for the QoreDataType constructor
public hashdecl QoreTypeInfo {
    #! the Qore type
    Type type;

    #! The name of the type
    *string name;

    #! The display name for the type
    *string display_name;

    #! The short plain-text description for the type
    *string short_desc;

    #! The markdown description for the type
    *string desc;

    #! type options
    *hash<auto> options;

    #! type tags
    *hash<auto> tags;

    #! The type path, if any
    *string path;

    #! Default value for type
    auto default_value;

    #! for enum types; allowed values
    *list<hash<AllowedValueInfo>> allowed_values;

    #! Does the type accept values not defined in allowed_values too?
    *bool allowed_values_creatable;

    #! for enum types; allowed values for elements for list types
    *list<hash<AllowedValueInfo>> element_allowed_values;

    #! Do elements of the list accept values not defined in element_allowed_values too?
    *bool element_allowed_values_creatable;
}

#! describes a data type based on a %Qore data type
/** @note %Qore "soft" types that do not accept @ref nothing also accept @ref null; to ensure that soft types
    inheriting this class do not accept @ref null, use the \c qore.no_null option in the constructor
*/
public class QoreDataType inherits AbstractDataProviderType {
    private {
        #! the Qore type; shared with the type when it is frozen (see shareHeldValues())
        Type type;

        #! The name of the type; if not set then the name of "type" is used instead
        string name;

        #! The display name for the type
        string display_name;

        #! The short plain-text description for the type
        string short_desc;

        #! The long description for the type in markdown
        string desc;

        #! flag for a Qore type whose class is derived from \c Type; see setOwnClass()
        transient bool own_class = False;

        #! flag for soft types
        bool soft_type;

        #! flag for "or nothing" types
        bool or_nothing_type;

        #! Default value for type
        auto default_value;

        #! hash of base types where no translations are performed; keys are type codes, not names
        /** @note
            - this hash wil not contain the primary type code for the type if such values might undergo translation in
              acceptsValue()
            - keys are %Qore type codes converted to integers, not type names
        */
        hash<string, bool> base_type_hash;

        #! hash of base types accepted by this type; keys are type names
        *hash<string, bool> accept_type_hash;

        #! hash of base types returned by this type; keys are type names
        *hash<string, bool> return_type_hash;

        #! hash of base types accepted by this type; keys are simple type names
        *hash<string, bool> accept_type_hash_simple;

        #! hash of base types returned by this type; keys are simple type names
        *hash<string, bool> return_type_hash_simple;

        #! hash of type codes accepted by the base type but not accepted by this type: code -> True
        hash<string, bool> blacklist_type_hash;

        #! for enum types; allowed values
        *list<hash<AllowedValueInfo>> allowed_values;

        #! Does the type accept values not defined in allowed_values too?
        *bool allowed_values_creatable;

        #! for enum types; allowed values for elements for list types
        *list<hash<AllowedValueInfo>> element_allowed_values;

        #! Do elements of the list accept values not defined in element_allowed_values too?
        *bool element_allowed_values_creatable;

        #! for enum fields; allowed values
        /** only supported for types that convert to a string
        */
        hash<string, bool> allowed_values_map;

        #! for enum fields; allowed values for elements for list types
        /** only supported for types that convert to a string
        */
        hash<string, bool> element_allowed_values_map;

        #! supported options
        const hash<string, hash<DataProviderTypeOptionInfo>> SupportedOptions = {
            "qore.no_null": <DataProviderTypeOptionInfo>{
                "type": Type::Boolean,
                "desc": "if `True` then `NULL` is not accepted on input; an optional type made from a type with this "
                    "option accepts `NOTHING` but not `NULL`; string types excepted, a type created as an "
                    "optional type ignores the option",
            },
        };

        #! map from normal types to soft types
        const hash<auto> SoftTypeMap = {
            "int": SoftIntType,
            "bool": SoftBoolType,
            "float": SoftFloatType,
            "number": SoftNumberType,
            "string": SoftStringType,
            "date": SoftDateType,
            "list": SoftAutoListType,
            "*int": SoftIntOrNothingType,
            "*bool": SoftBoolOrNothingType,
            "*float": SoftFloatOrNothingType,
            "*number": SoftNumberOrNothingType,
            "*string": SoftStringOrNothingType,
            "*date": SoftDateOrNothingType,
            "*list": SoftAutoListOrNothingType,
        };
    }

    #! creates the type
    /** @param info the type definition

        @throw TYPE-VALUE-ERROR an allowed value or element choice in \a info is a string with a NUL character,
        which cannot be a key of the set of allowed values
    */
    constructor(hash<QoreTypeInfo> info) : AbstractDataProviderType(info.path) {
        init(info);
    }

    #! creates the type
    constructor(Type type, *hash<auto> options, *hash<auto> tags, auto default_value, *hash<NameDescInfo> attr,
            *string path) : AbstractDataProviderType(path) {
        init(<QoreTypeInfo>{
            "name": attr.name,
            "display_name": attr.display_name,
            "short_desc": attr.short_desc,
            "desc": attr.desc,
            "type": type,
            "options": options,
            "tags": tags,
            "default_value": default_value,
            "path": path,
        });
    }

    #! returns the type name
    string getName() {
        return name ?? type.getName();
    }

    #! Returns the type's display name
    /** @return the type's display name

        @since DataProvider 3.0
    */
    string getDisplayName() {
        return display_name ?? path ?? AbstractDataField::getDisplayName(getName());
    }

    #! Returns the type's short description
    /** @return the plain-text short description for the type

        @since DataProvider 3.0
    */
    string getShortDescription() {
        return short_desc ?? AbstractDataField::getShortDescription(getDesc());
    }

    #! Returns the description
    string getDesc() {
        return desc ?? sprintf("Qore data type %y", type.getName());
    }

    #! returns supported options
    *hash<string, hash<DataProviderTypeOptionInfo>> getSupportedOptions() {
        return or_nothing_type ? NOTHING : SupportedOptions;
    }

    #! returns the base type for the type, if any
    *Type getValueType() {
        return type;
    }

    #! returns a hash of native base type code where no translations are performed; keys are type codes, not names
    *hash<string, bool> getDirectTypeHash() {
        return base_type_hash;
    }

    #! Returns the codes of the types of the values that the type has, also if its options convert them; keys are type
    #! codes
    /** @since DataProvider 3.66
    */
    *hash<string, bool> getValueTypeCodes() {
        return base_type_hash + {type.getBaseTypeCode().toString(): True};
    }

    #/! Returns @ref True if this type has a default value
    /** @par Example:
        @code{.py}
    bool b = t.hasDefaultValue();
        @endcode

        @return @ref True if this type has a default value

        @since DataProvider 3.0
    */
    bool hasDefaultValue() {
        return exists default_value;
    }

    #//! Returns the default value for the type or @ref nothing if the type has no default value
    /** @par Example:
        @code{.py}
    auto v = t.getDefaultValue();
        @endcode

        @return the default value for the type or @ref nothing if the type has no default value

        @since DataProvider 3.0
    */
    auto getDefaultValue() {
        return default_value;
    }

    #! Get allowed values
    *list<hash<AllowedValueInfo>> getAllowedValues() {
        return allowed_values;
    }

    #! Get allowed values
    *hash<string, bool> getAllowedValueMap() {
        return allowed_values_map;
    }

    #! Get the "allowed values creatable" flag
    bool getAllowedValuesCreatable() {
        return allowed_values_creatable ?? False;
    }

    #! Get element allowed values
    *list<hash<AllowedValueInfo>> getElementAllowedValues() {
        return element_allowed_values;
    }

    #! Get allowed values
    *hash<string, bool> getElementAllowedValueMap() {
        return element_allowed_values_map;
    }

    #! Get the "element allowed values creatable" flag
    bool getElementAllowedValuesCreatable() {
        return element_allowed_values_creatable ?? False;
    }

    #! returns the subtype (for lists or hashes) if there is only one
    *AbstractDataProviderType getElementType() {
        if (*Type elementType = type.getElementType()) {
            return Priv::get_data_type(elementType);
        }
    }

    #! returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type

        @note A class derived from \c Type that overrides its \c acceptsValue() method must do so with a parameter that
        takes every value: if it overrides the method for some values only, the others are refused with
        \c INVALID-FUNCTION-ACCESS in a %Program with @ref Qore::PO_NO_REFLECTION
    */
    auto acceptsValue(auto value) {
        # the methods of an object are not called to find out what it is
        if (blacklist_type_hash
                && blacklist_type_hash{Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode()}) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept values of type %y", getName(),
                Qore::type(value));
        }
        # Only use default value when value is truly missing, not when NULL is explicitly passed
        if (!exists value && exists default_value) {
            return default_value;
        }
        # the language's conversion turns text that is no number or date into a zero value
        if (soft_type && value instanceof string && value.val()) {
            switch ((own_class ? Priv::get_callable_type(type, "getBaseTypeCode") : type).getBaseTypeCode()) {
                case NT_INT:
                case NT_FLOAT:
                case NT_NUMBER:
                    DataProviderSoftText::checkNumber(value, getName());
                    break;
                case NT_DATE:
                    try {
                        value = date(value);
                    } catch (hash<ExceptionInfo> ex) {
                        if (ex.err != "INVALID-DATE") {
                            rethrow;
                        }
                        rethrow "TYPE-VALUE-ERROR", sprintf("value %y cannot be parsed by type %y: %s", value,
                            getName(), ex.desc), ex.arg;
                    }
                    break;
            }
        }
        if (constraints || allowed_values || element_allowed_values) {
            return acceptsValueCheck(value, value);
        }
        # a value of a type without restrictions is only converted: this is done for each element of a list
        try {
            # a call resolved at run time is refused for a sandboxed Program that cannot use reflection (qore#9939); the
            # restrictions are read here and not in a function, as every conversion comes here
            value = get_parse_options() & PO_NO_REFLECTION
                ? Priv::assign_type_value(type, value, own_class)
                : type.acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            # the only thing checked here is the value given by the caller, so this is a refused value and not a type
            # error in the code; see AbstractDataProviderType::getValueErrorCode()
            if (ex.err != "RUNTIME-TYPE-ERROR") {
                rethrow;
            }
            rethrow "TYPE-VALUE-ERROR", ex.desc, ex.arg;
        }
        checkConstraints(value);
        return value;
    }

    #! Performs type conversion and constraint/allowed-value checks preserving the original pre-conversion input
    private auto acceptsValueCheck(auto value, auto orig, *string number_format) {
        int pre_tc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        if (blacklist_type_hash && blacklist_type_hash{pre_tc}) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept values of type %y", getName(),
                Qore::type(value));
        }
        # Only use default value when value is truly missing, not when NULL is explicitly passed
        if (!exists value && exists default_value) {
            return default_value;
        }
        try {
            # a call resolved at run time is refused for a sandboxed Program that cannot use reflection (qore#9939); the
            # restrictions are read here and not in a function, as every conversion comes here
            value = get_parse_options() & PO_NO_REFLECTION
                ? Priv::assign_type_value(type, value, own_class)
                : type.acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            # the only thing checked here is the value given by the caller, so this is a refused value and not a type
            # error in the code; see AbstractDataProviderType::getValueErrorCode()
            if (ex.err != "RUNTIME-TYPE-ERROR") {
                rethrow;
            }
            rethrow "TYPE-VALUE-ERROR", ex.desc, ex.arg;
        }
        int vtc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        # only a number can differ from the value that was given
        auto check_value = (value instanceof int || value instanceof number)
                && ((allowed_values && !allowed_values_creatable) || constraints)
            ? DataProviderAllowedValueKeys::getCheckValue(orig, value, number_format)
            : value;
        # no value, or null, which an optional type accepts, is not one of its choices
        if (allowed_values && !allowed_values_creatable && exists value
                && !(vtc == NT_NULL && (isOrNothingType() || getAcceptTypeHash()."null"))) {
            if (!DataProviderAllowedValueKeys::contains(allowed_values_map, check_value)) {
                throw "TYPE-VALUE-ERROR", sprintf("Type %y does not accept value %s; allowed values: %s",
                    getQoreTypeName(),
                    formatConstraintValue(check_value != value ? orig : value),
                    formatConstraintValue(map $1.value, allowed_values));
            }
        }
        if (element_allowed_values_map) {
            *AbstractDataProviderType etype = getElementType();
            *string elem_fmt = etype ? etype.getOptionValue("number.format") : NOTHING;
            int otc = Qore::type(orig) == Type::Object ? NT_OBJECT : orig.typeCode();
            bool pair_list = otc == NT_LIST && vtc == NT_LIST
                && orig.size() == value.size();
            bool pair_scalar = otc != NT_LIST && vtc == NT_LIST && value.size() == 1;
            foreach auto v in (value) {
                bool paired = pair_list || pair_scalar;
                auto orig_elem = pair_list ? orig[$#] : (pair_scalar ? orig : v);
                auto check_elem = paired
                    ? DataProviderAllowedValueKeys::getCheckValue(orig_elem, v, elem_fmt)
                    : v;
                if (!DataProviderAllowedValueKeys::contains(element_allowed_values_map, check_elem)) {
                    throw "TYPE-VALUE-ERROR", sprintf("Type %y does not accept value %s; allowed "
                        "values for elements: %s", getQoreTypeName(),
                        formatConstraintValue((paired && check_elem != v) ? orig_elem : v),
                        formatConstraintValue(map $1.value, element_allowed_values));
                }
            }
        } else if (element_allowed_values && !element_allowed_values_creatable) {
            foreach auto v in (value) {
                if (!inlist(v, element_allowed_values)) {
                    throw "TYPE-VALUE-ERROR", sprintf("Type %y does not accept value %s; allowed "
                        "values for elements: %s", getQoreTypeName(),
                        formatConstraintValue(v),
                        formatConstraintValue(map $1.value, element_allowed_values));
                }
            }
        }
        checkConstraints(check_value);
        return value;
    }

    #! Records whether the class of the Qore type is derived from \c Type; called whenever the type is set
    /** The methods of such a type are called in another way for code that cannot use reflection (qore#9939); a
        conversion does not ask for the class each time
    */
    private:internal setOwnClass() {
        own_class = Priv::is_own_type_class(type);
    }

    #! Returns the name of the Qore type for an error text
    private:internal string getQoreTypeName() {
        return Priv::get_callable_type(type, "getName").getName();
    }

    #! returns the fields of the data structure; if any
    *hash<string, AbstractDataField> getFields() {
        # this method intentionally left blank
    }

    #! returns a hash of base types accepted by this type; keys are type names
    hash<string, bool> getAcceptTypeHash(*bool simple) {
        return simple ? accept_type_hash_simple : accept_type_hash;
    }

    #! returns a hash of base types returned by this type; keys are type names
    hash<string, bool> getReturnTypeHash(*bool simple) {
        return simple ? return_type_hash_simple : return_type_hash;
    }

    #! returns a description of the type as a hash
    hash<DataTypeInfo> getInfo(*bool simple) {
        hash<DataTypeInfo> base = AbstractDataProviderType::getInfo(simple);
        # a reference in a type graph description describes nothing else
        if (base.type_ref) {
            return base;
        }
        # a plain hash is added, so that the members that are not given keep the values of the base info
        hash<DataTypeInfo> rv = cast<hash<DataTypeInfo>>(base + {
            "allowed_values": allowed_values,
            "allowed_values_creatable": allowed_values_creatable ?? False,
            "element_allowed_values": element_allowed_values,
            "element_allowed_values_creatable": element_allowed_values_creatable ?? False,
        });
        if ((base_type_hash{NT_HASH} || base_type_hash{NT_ALL}) && !rv.fields) {
            rv.can_manage_fields = True;
        }
        # a list type says whether it is a soft list, which converts a single value to a list
        if (self instanceof SoftListDataType) {
            rv.soft_list = True;
        } else if (self instanceof ListDataType) {
            rv.soft_list = False;
        } else if (rv.base_type == "list") {
            rv.soft_list = (type.getName() =~ /^\*?softlist</) ? True : False;
        }
        return rv;
    }

    #! returns a "soft" type equivalent to the current type
    /** @return a "soft" type equivalent to the current type
    */
    AbstractDataProviderType getSoftType() {
        if (!soft_type) {
            # check if a soft type exists
            *Type soft_type = SoftTypeMap{type.getName()};
            if (soft_type) {
                return keepNullOption(new QoreDataType(soft_type, options, tags, default_value))
                    .copyWithConstraints(constraints);
            }
        }
        return self;
    }

    #! returns an "or nothing" type equivalent to the current type
    /** @return an "or nothing" type equivalent to the current type
    */
    AbstractDataProviderType getOrNothingType() {
        if (!or_nothing_type) {
            QoreDataType rv = self.copy();
            if (rv.name && rv.name !~ /^\*/) {
                rv.name = "*" + rv.name;
            }
            if (rv.display_name && rv.display_name !~ /^\*/) {
                rv.display_name = "*" + display_name;
            }
            rv.or_nothing_type = True;
            rv.accept_type_hash_simple."nothing" = rv.accept_type_hash."nothing" = True;
            rv.return_type_hash_simple."nothing" = rv.return_type_hash."nothing" = True;
            if (!options."qore.no_null") {
                rv.accept_type_hash_simple."null" = rv.accept_type_hash."null" = True;
            }
            rv.type = type.getOrNothingType();
            rv.setOwnClass();
            if (options."qore.no_null") {
                # the option can have been set after the type was created
                rv.refuseNull();
            } else {
                # the option can have been removed after the type was created
                remove rv.blacklist_type_hash{NT_NULL};
            }
            return rv;
        }
        return self;
    }

    #! Makes the type refuse @ref null, as the option \c qore.no_null does for a type created with it
    /** An optional type does not support the option itself (see getSupportedOptions()), so it has to be given to an
        optional type that is made from a type with the option
    */
    private refuseNull() {
        options."qore.no_null" = True;
        remove accept_type_hash."null";
        remove accept_type_hash_simple."null";
        blacklist_type_hash{NT_NULL} = True;
    }

    #! Returns the sets of types that the type takes, which can change with its options
    private *hash<auto> getOptionState() {
        return {
            "base_type_hash": base_type_hash,
            "accept_type_hash": accept_type_hash,
            "accept_type_hash_simple": accept_type_hash_simple,
            "blacklist_type_hash": blacklist_type_hash,
        };
    }

    #! Restores the sets of types that the type takes
    private restoreOptionState(*hash<auto> state) {
        foreach hash<auto> i in (state.pairIterator()) {
            if (exists i.value) {
                self{i.key} = i.value;
            } else {
                remove self{i.key};
            }
        }
    }

    #! Sets whether values of the type's base type are taken as they are; see getDirectTypeHash()
    /** @param direct False if an option of the type converts such values, so that they must go through acceptsValue()

        @since DataProvider 3.66
    */
    private setBaseTypeDirect(bool direct) {
        string code = type.getBaseTypeCode().toString();
        if (direct) {
            base_type_hash{code} = True;
        } else {
            remove base_type_hash{code};
        }
    }

    #! Returns the type given, made by a conversion of this type; if this type is optional and has the option
    #! \c qore.no_null, the type given gets it as well
    private QoreDataType keepNullOption(QoreDataType rv) {
        if (or_nothing_type && options."qore.no_null") {
            rv.refuseNull();
        }
        return rv;
    }

    #! Returns a mandatory (i.e. not "or nothing") type equivalent to the current type
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable mandatory type

        @return a mandatory (i.e. not "or nothing") type equivalent to the current type; a type whose value type
        accepts @ref nothing in any case, such as \c auto, has no mandatory equivalent and is returned itself
    */
    AbstractDataProviderType getMandatoryType() {
        if (or_nothing_type && !type.getMandatoryType().isOrNothingType()) {
            QoreDataType rv = self.copy();
            if (rv.name && rv.name =~ /^\*/) {
                rv.name = rv.name[1..];
            }
            if (rv.display_name && rv.display_name =~ /^\*/) {
                rv.display_name = rv.display_name[1..];
            }
            rv.or_nothing_type = False;
            remove rv.accept_type_hash_simple."nothing";
            remove rv.accept_type_hash."nothing";
            remove rv.accept_type_hash_simple."null";
            remove rv.accept_type_hash."null";
            remove rv.return_type_hash_simple."nothing";
            remove rv.return_type_hash."nothing";
            remove rv.return_type_hash_simple."null";
            remove rv.return_type_hash."null";
            remove rv.base_type_hash{NT_NOTHING};
            remove rv.base_type_hash{NT_NULL};
            rv.type = type.getMandatoryType();
            rv.setOwnClass();
            return rv;
        }
        return self;
    }

    #! Common constructor initializer
    private init(hash<QoreTypeInfo> info) {
        type = info.type;
        name = info.name ?? info.type.getName();
        display_name = info.display_name ?? AbstractDataField::getDisplayName(name);
        if (info.short_desc.val()) {
            short_desc = info.short_desc;
        }
        if (info.desc.val()) {
            desc = info.desc;
        }
        setOwnClass();
        Type type = info.type;
        base_type_hash{type.getBaseTypeCode()} = True;
        if (type.isOrNothingType()) {
            base_type_hash{NT_NOTHING} = True;
            or_nothing_type = True;
        } else {
            or_nothing_type = False;
        }
        soft_type = (type.getName() =~ /^.?soft/);

        # set options after setting base type info
        if (info.options) {
            setOptions(info.options);
        }
        if (info.tags) {
            tags = info.tags;
        }

        default_value = info.default_value;

        accept_type_hash = type.getAcceptTypeHash();
        return_type_hash = type.getReturnTypeHash();
        accept_type_hash_simple = type.getAcceptTypeHash(True);
        return_type_hash_simple = type.getReturnTypeHash(True);

        if (options."qore.no_null") {
            accept_type_hash -= "null";
            accept_type_hash_simple -= "null";
            blacklist_type_hash{NT_NULL} = True;
        }

        allowed_values = info.allowed_values;
        allowed_values_creatable = info.allowed_values_creatable;
        if (info.allowed_values && !info.allowed_values_creatable) {
            # NOTE: requires values that can be converted to a string hash key to simulate a set
            DataProviderAllowedValueKeys::check(allowed_values);
            allowed_values_map = DataProviderAllowedValueKeys::buildMap(allowed_values);
        }
        element_allowed_values = info.element_allowed_values;
        element_allowed_values_creatable = info.element_allowed_values_creatable;
        if (info.element_allowed_values && !info.element_allowed_values_creatable) {
            # NOTE: requires values that can be converted to a string hash key to simulate a set
            DataProviderAllowedValueKeys::check(element_allowed_values);
            element_allowed_values_map = DataProviderAllowedValueKeys::buildMap(element_allowed_values);
        }
    }

    # assigs the object's members after deserialization
    private:internal deserializeMembers(hash<auto> members) {
        # the transient members of AbstractDataProviderType are never taken from the data: a type that is read is new,
        # and has the shared_object flag that a type created by the same code gets; tenant_owned is not in the list, as
        # it is private:internal in the base class, and an assignment here does not reach it
        self += members - ("shared_object", "frozen", "decimal_limits", "enum_cache", "pattern_cache");
        frozen = False;
        setOwnClass();
        # for type objects serialized before the accept_type_hash_simple attribute was added
        if (!accept_type_hash_simple) {
            accept_type_hash_simple = type.getAcceptTypeHash(True);
        }
        # for type objects serialized before the return_type_hash_simple attribute was added
        if (!return_type_hash_simple) {
            return_type_hash_simple = type.getReturnTypeHash(True);
        }
    }

    #! Marks the Qore type that the type holds as shared; see AbstractDataProviderType::shareHeldValues()
    /** @since DataProvider 3.28
    */
    private shareHeldValues() {
        # an immutable value, which every caller of a registry of the type gets with it (qore#8992)
        SandboxManager::shareObject(type, False);
    }
}
}

# Private namespace
namespace Priv {
#! The path of the class Type
const TypeClassPath = Class::forName("Reflection::Type").getPathName();

#! Returns True if the class of a type is derived from Type
bool sub is_own_type_class(Type type) {
    Class cls = Class::getClass(type);
    return cls.getPathName() != TypeClassPath;
}

#! Returns the object to call a method of a type with
/** Any call with an object of a class derived from Type is resolved at run time, so a method that such a class
    inherits from Type is refused if the calling code is governed by a sandbox and cannot use reflection (qore#9939).
    It is called with the Qore type that the object holds instead, which gives the same result.  A method that the
    class overrides is code of the class and is called with the object itself.

    @param type the type
    @param method_name the name of the method

    @return the type itself, or the Qore type that it holds if its class is derived from Type and does not override the
    method
*/
Type sub get_callable_type(Type type, string method_name) {
    Class cls = Class::getClass(type);
    if (cls.getPathName() == TypeClassPath) {
        return type;
    }
    hash<MethodAccessInfo> info = cls.findNormalMethod(method_name);
    # variables that always have a type; see assign_type_value()
    NormalMethod found = info.method;
    Class owner = found.getClass();
    if (owner.getPathName() != TypeClassPath) {
        return type;
    }
    TypedHash holder = TypedHash::create(({"name": "value", "type": type},), "value");
    TypedHashMember member = holder.getMember("value");
    return member.getType();
}

#! Returns the value as the Qore type converts it
/** Only for code that cannot use reflection: the value is given to the type in a variable with a type of its own, so
    that the call is resolved when this code is parsed.  A call that is resolved at run time, as with a value of any type
    or for a type that may be missing, is checked with the restrictions of the calling code as well, so it is refused
    if that code is governed by a sandbox and cannot use reflection (qore#9939).

    @param type the type
    @param value the value to assign to the type
    @param own_class True if the class of the type is derived from Type, see is_own_type_class()

    @return the value to be assigned; can be converted by the type

    @throw RUNTIME-TYPE-ERROR value cannot be assigned to type
*/
auto sub assign_type_value(Type type, auto value, bool own_class = False) {
    if (own_class) {
        type = get_callable_type(type, "acceptsValue");
    }
    # first, and with a function: the class of an object can have methods with the names of those used below
    if (Qore::type(value) == Type::Object) {
        object v = value;
        return type.acceptsValue(v);
    }
    # an enum value would lose its type in a variable of its base type
    switch (value.isEnum() ? NT_ALL : value.typeCode()) {
        case NT_STRING: {
            string v = value;
            return type.acceptsValue(v);
        }
        case NT_INT: {
            int v = value;
            return type.acceptsValue(v);
        }
        case NT_BOOLEAN: {
            bool v = value;
            return type.acceptsValue(v);
        }
        case NT_FLOAT: {
            float v = value;
            return type.acceptsValue(v);
        }
        case NT_NUMBER: {
            number v = value;
            return type.acceptsValue(v);
        }
        case NT_DATE: {
            date v = value;
            return type.acceptsValue(v);
        }
        case NT_BINARY: {
            binary v = value;
            return type.acceptsValue(v);
        }
        case NT_HASH: {
            hash<auto> v = value;
            return type.acceptsValue(v);
        }
        case NT_LIST: {
            list<auto> v = value;
            return type.acceptsValue(v);
        }
        case NT_NOTHING: {
            nothing v = value;
            return type.acceptsValue(v);
        }
        case NT_NULL:
            return type.acceptsValue(NULL);
    }
    # enum values and code have no type that a variable can declare for such a call
    if (own_class && is_own_type_class(type)) {
        # a class derived from Type checks its values itself; the call of its method is not one of reflection
        return type.acceptsValue(value);
    }
    # the value is converted as the member of a hash with this type
    TypedHash holder = TypedHash::create(({"name": "value", "type": type},), "value");
    hash<auto> given = {"value": value};
    hash<auto> converted = holder.doCast(given);
    return converted.value;
}

#! Returns the type of a value
/** Type::getType() called with a value of any type is resolved at run time, so it is refused if the calling code is
    governed by a sandbox and cannot use reflection (see assign_type_value()).  A list or a hash is given in a variable
    with a type of its own, which keeps the exact type.  For any other value the type of a list with it as the only
    element gives the exact type of the element (qore#9939).

    @param value the value

    @return the type of the value
*/
Type sub get_value_type(auto value) {
    # not as elements of a list: one level more can pass the limit of nested types, which gives "auto" for the element;
    # an object is no list or hash, and its class can have a method with the name of the one used here
    switch (Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode()) {
        case NT_LIST: {
            list<auto> v = value;
            return Type::getType(v);
        }
        case NT_HASH: {
            hash<auto> v = value;
            return Type::getType(v);
        }
    }
    list<auto> values = (value,);
    Type list_type = Type::getType(values);
    return list_type.getElementType();
}

# checks the text that a soft numeric or date type converts, so that text that is no number or date is refused
# instead of becoming a zero value
class DataProviderSoftText {
    public {
        #! a decimal number as text, with an optional sign, fraction and exponent, and white space around it
        const NumberRegex = "^[[:space:]]*[-+]?([0-9]+(\\.[0-9]*)?|\\.[0-9]+)([eE][-+]?[0-9]+)?[[:space:]]*$";
    }

    #! refuses text that is not a decimal number
    /** @throw TYPE-VALUE-ERROR the text is not a decimal number
    */
    static checkNumber(string value, string type_name) {
        if (!regex(value, NumberRegex)) {
            throw "TYPE-VALUE-ERROR", sprintf("value %y cannot be parsed by type %y; the input data contains "
                "non-numeric text", value, type_name);
        }
    }

    #! refuses text that is not a number in the given format
    /** @param value the text to check
        @param format the format of the number: the first character is the thousands separator, the second the
        decimal point, as for @ref Qore::parse_float() "parse_float()"
        @param type_name the name of the type, for the error

        @see DataProvider::isFormattedNumber()

        @throw TYPE-VALUE-ERROR the text is not a number in the format
    */
    static checkFormattedNumber(string value, string format, string type_name) {
        if (!DataProvider::isFormattedNumber(value, format)) {
            throw "TYPE-VALUE-ERROR", sprintf("value %y cannot be parsed by type %y with number format %y; the input "
                "data contains non-numeric text or separators in the wrong places", value, type_name, format);
        }
    }
}
}
