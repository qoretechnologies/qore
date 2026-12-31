# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SoftListDataType class definition

/** SoftListDataType.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! describes a data type based on a hash
/** @note The %Qore type is an untyped soft list in the same cases as in @ref DataProvider::ListDataType "ListDataType"
*/
public class SoftListDataType inherits ListDataType {
    #! creates the object
    constructor(hash<QoreTypeInfo> info, Type element_type = AutoType) : ListDataType(info, element_type) {
    }

    #! creates the object
    constructor(hash<QoreTypeInfo> info, *AbstractDataProviderType element_type) : ListDataType(info, element_type) {
    }

    #! creates the object
    constructor(AbstractDataProviderType element_type, bool or_nothing = False, *hash<auto> options, *hash<auto> tags,
            *list<auto> default_value, *hash<NameDescInfo> attr)
            : ListDataType(attr.name ?? sprintf("%ssoftlist<%s>", or_nothing ? "*" : "", element_type.getName()),
            SoftListDataType::getQoreType(element_type, or_nothing), element_type,
            or_nothing, options, tags, default_value, attr) {
    }

    #! creates the object
    constructor(Type element_type, bool or_nothing = False, *hash<auto> options, *hash<auto> tags,
            *list<auto> default_value, *hash<NameDescInfo> attr)
            : ListDataType(attr.name ?? sprintf("%ssoftlist<%s>", or_nothing ? "*" : "", element_type.getName()),
            SoftListDataType::getQoreType(element_type, or_nothing), Priv::get_data_type(element_type),
            or_nothing, options, tags, default_value, attr) {
    }

    #! creates the object
    constructor(string name, AbstractDataProviderType element_type, bool or_nothing = False, *hash<auto> options,
            *hash<auto> tags, *list<auto> default_value, *hash<NameDescInfo> attr)
            : ListDataType(name, SoftListDataType::getQoreType(element_type, or_nothing),
            element_type, or_nothing, options, tags, default_value, attr) {
    }

    #! creates the object
    constructor(string name, Type element_type, bool or_nothing = False, *hash<auto> options, *hash<auto> tags,
            *list<auto> default_value, *hash<NameDescInfo> attr)
            : ListDataType(name,
            SoftListDataType::getQoreType(element_type, or_nothing), Priv::get_data_type(element_type),
            or_nothing, options, tags, default_value, attr) {
    }

    #! Returns a hash of types accepted by this type; keys are type names
    /** The Qore soft list type accepts @ref nothing, which a mandatory data type does not; whether a soft list
        type is created as mandatory or converted to one with getMandatoryType(), its accepted types are the same

        @param simple if @ref True, return simplified type names

        @return a hash of types accepted by this type; keys are type names

        @since DataProvider 3.8
    */
    hash<string, bool> getAcceptTypeHash(*bool simple) {
        hash<string, bool> rv = ListDataType::getAcceptTypeHash(simple);
        if (!or_nothing_type) {
            rv -= ("nothing", "null");
        }
        return rv;
    }

    #! returns the subtype (for lists or hashes) if there is only one
    *AbstractDataProviderType getElementType() {
        return element_type;
    }

    #! returns the fields of the data structure; if any
    *hash<string, AbstractDataField> getFields() {
        # this method intentionally left blank
    }

    #! Checks a value that is not a part of another value; see Priv::ValueCheckBudget::begin()
    private:internal auto acceptsOutermostValue(auto value) {
        on_exit {
            # inline, as a call can fail at the stack limit, which can also have left the counts of the unions too high
            remove Priv::checked_value;
            remove Priv::check_budget;
            Priv::alternatives = Priv::nested = Priv::checks = 0;
            remove Priv::part_limits;
        }
        Priv::ValueCheckBudget::begin(value);
        auto rv;
        try {
            rv = SoftListDataType::acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            Priv::ValueCheckBudget::finishCurrent();
            rethrow;
        }
        Priv::ValueCheckBudget::finishCurrent();
        return rv;
    }

    #! returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type

        @note A missing optional collection returns NOTHING without validating an item. A configured
        collection default is converted and validated item by item. Explicit list items, including NOTHING
        or NULL, still pass through the element type; an explicit NULL does not select a default.

        @par Example: an optional list of invoice references
        @code{.py}
        SoftListDataType references(StringType, True);
        @assert(references.acceptsValue(NOTHING) === NOTHING);
        @assert(references.acceptsValue("INV-2026-0042") == ("INV-2026-0042",));
        @endcode
    */
    auto acceptsValue(auto value) {
        if (!Priv::checked_value) {
            return acceptsOutermostValue(value);
        }

        on_error rethrow $1.err, sprintf("%s (while accepting a value of type %y for type %y (%s)", $1.desc,
            value.fullType(), name, type.getName());

        if (!exists value) {
            if (exists default_value) {
                value = default_value;
            } else if (or_nothing_type) {
                return;
            } else {
                # like the Qore "list" type, only an "or nothing" soft list accepts no value
                throw "TYPE-VALUE-ERROR", sprintf("type %y requires a value", name);
            }
        }
        *bool counting = Priv::ValueCheckBudget::countSize(value);
        string typename = value.type();
        if (counting && typename != Type::List && ++Priv::checks > Priv::next_stop) {
            Priv::check_budget.stop();
        }
        auto rv = typename == Type::List
            ? (counting
                ? (map element_type.acceptsValue($1), value,
                    ++Priv::checks <= Priv::next_stop || Priv::check_budget.stop())
                : (map element_type.acceptsValue($1), value))
            : (element_type.acceptsValue(value),);
        checkConstraints(rv);
        return rv;
    }

    #! common constructor initialization
    private init(AbstractDataProviderType element_type, bool or_nothing) {
        string element_type_name = element_type.getName();
        name = sprintf("%ssoftlist<%s>", or_nothing ? "*" : "", element_type_name);
        self.element_type = element_type;
        accept_type_hash_simple = accept_type_hash = return_type_hash = return_type_hash_simple = {
            Type::List: True,
        };
        if (or_nothing) {
            accept_type_hash_simple."nothing" = accept_type_hash."nothing" = True;
            return_type_hash_simple."nothing" = return_type_hash."nothing" = True;
        }
        *Type element_base_type = element_type.getValueType();
        if (element_base_type) {
            accept_type_hash += element_base_type.getAcceptTypeHash();
            accept_type_hash_simple += element_base_type.getAcceptTypeHash();
        }
        if (accept_type_hash."any") {
            accept_type_hash_simple = accept_type_hash = {"any": True};
        }
    }

    #! Returns the type name generated for a list of the given element type
    /** @param element_type the element type

        @return the type name generated for a soft list of \a element_type

        @since DataProvider 3.8
    */
    private string getListTypeName(AbstractDataProviderType element_type) {
        return sprintf("%ssoftlist<%s>", or_nothing_type ? "*" : "", element_type.getName());
    }

    #! Returns the underlying %Qore type for this type
    private Type getQoreType(Type element_type, bool or_nothing) {
        return Priv::get_list_type(sprintf("%ssoftlist<%s>", or_nothing ? "*" : "", element_type.getName()),
            element_type, or_nothing ? SoftAutoListOrNothingType : SoftAutoListType);
    }

    #! Returns the underlying %Qore type for this type
    /** Not every data type has a single %Qore type behind it -- a union type produced by an OpenAPI
        \c anyOf or \c oneOf has none -- so a list of such elements falls back to an untyped list rather
        than failing to resolve a type name.  The fallback is an untyped *soft* list; this type accepts a
        single value in place of a list whatever its element type is, so a plain list would advertise an
        acceptance rule that @ref DataProvider::SoftListDataType::acceptsValue() "acceptsValue()" does not
        apply.

        @since DataProvider 3.8
    */
    private Type getQoreType(AbstractDataProviderType element_type, bool or_nothing) {
        *Type qtype = element_type.getValueType();
        return qtype
            ? SoftListDataType::getQoreType(qtype, or_nothing)
            : (or_nothing ? SoftAutoListOrNothingType : SoftAutoListType);
    }
}
}
