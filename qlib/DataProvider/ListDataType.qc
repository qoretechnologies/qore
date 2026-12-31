# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ListDataType class definition

/** ListDataType.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
/** @note If the element type is a @ref hashdecl "hashdecl" that only the caller's code declares, or one that has the
    name of another hashdecl that this module knows, the %Qore type is an untyped list, so isAssignableFrom() is
    @ref True for a list of any elements; the elements are checked with the value in
    @ref DataProvider::ListDataType::acceptsValue() "acceptsValue()"
*/
public class ListDataType inherits QoreDataType {
    private {
        #! element type
        AbstractDataProviderType element_type;
    }

    #! creates the object
    constructor(hash<QoreTypeInfo> info, Type element_type = AutoType) : QoreDataType(ListDataType::checkInfo(info)) {
        self.element_type = Priv::get_data_type(element_type);
    }

    #! creates the object
    constructor(hash<QoreTypeInfo> info, AbstractDataProviderType element_type)
            : QoreDataType(ListDataType::checkInfo(info)) {
        self.element_type = element_type;
        if (element_type.getTags().dynamic) {
            setDynamicTag();
        }
    }

    #! creates the object
    private constructor(string name, Type qelement_type, AbstractDataProviderType element_type, bool or_nothing,
            *hash<auto> options, *hash<auto> tags, *list<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(qelement_type, options, tags, default_value, attr) {
        self.name = name;
        self.element_type = element_type;
    }

    #! creates the object
    constructor(AbstractDataProviderType element_type, bool or_nothing = False, *hash<auto> options,
            *hash<auto> tags, *list<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(ListDataType::getQoreType(element_type, or_nothing), options, tags,
                default_value, attr) {
        # a name that was given stays
        if (!attr.name && (!name || !element_type.getValueType()
                || Priv::has_no_list_type(type, element_type.getValueType()))) {
            name = sprintf("%slist<%s>", or_nothing ? "*" : "", element_type.getName());
        }
        self.element_type = element_type;
        if (element_type.getTags().dynamic) {
            setDynamicTag();
        }
    }

    #! creates the object
    constructor(Type element_type, bool or_nothing = False, *hash<auto> options, *hash<auto> tags,
            *list<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(ListDataType::getQoreType(element_type, or_nothing), options, tags, default_value, attr) {
        if (!attr.name && (!name || Priv::has_no_list_type(type, element_type))) {
            name = sprintf("%slist<%s>", or_nothing ? "*" : "", element_type.getName());
        }
        self.element_type = Priv::get_data_type(element_type);
    }

    #! creates the object
    constructor(string name, AbstractDataProviderType element_type, bool or_nothing = False, *hash<auto> options,
            *hash<auto> tags, *list<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(ListDataType::getQoreType(element_type, or_nothing), options, tags,
                default_value, attr) {
        self.name = name;
        self.element_type = element_type;
        if (element_type.getTags().dynamic) {
            setDynamicTag();
        }
    }

    #! creates the object
    constructor(string name, Type element_type, bool or_nothing = False, *hash<auto> options, *hash<auto> tags,
            *list<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(ListDataType::getQoreType(element_type, or_nothing), options, tags, default_value, attr) {
        self.name = name;
        self.element_type = Priv::get_data_type(element_type);
    }

    #! Copies the object and assigns a new element type to the copy
    ListDataType copyWithElementType(AbstractDataProviderType element_type) {
        ListDataType rv = copy();
        rv.setElementTypeIntern(element_type);
        return rv;
    }

    #! Returns a "soft" type equivalent to the current type
    /** The element type is converted as well; without this, a soft conversion would leave every type reachable
        through a list unconverted.

        @return a list of the same kind whose element type is the soft equivalent of this type's element type

        @since DataProvider 3.8
    */
    AbstractDataProviderType getSoftType() {
        # an unparameterized list type has a soft equivalent of its own in the base class, which replaces the list
        # entirely; the element type carries no information in that case
        AbstractDataProviderType base_soft = QoreDataType::getSoftType();
        # the element type is not guaranteed to be set; getDesc() allows for it as well
        if (!element_type || get_object_unique_hash(base_soft) != get_object_unique_hash(self)) {
            return base_soft;
        }
        # hold a conversion scope and publish this type before converting the element type, so that a type shared
        # with another part of the graph is converted once and a recursive edge resolves to this object; see
        # AbstractDataProviderType::getSoftTypeShared()
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        ListDataType rv = copy();
        AbstractDataProviderType::publishSoftType(self, rv);
        rv.setElementTypeIntern(AbstractDataProviderType::getSoftTypeShared(element_type));
        return rv;
    }

    #! Returns the description
    string getDesc() {
        return desc ?? sprintf("Qore type %slist<%s>", accept_type_hash."nothing" ? "*" : "",
            element_type ? element_type.getName() : "auto");
    }

    #! returns the base type for the type, if any
    *Type getValueType() {
        return type;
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
            rv = ListDataType::acceptsValue(value);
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
    */
    auto acceptsValue(auto value) {
        if (!Priv::checked_value) {
            return acceptsOutermostValue(value);
        }
        # the elements are converted as a whole before they are checked one by one
        *bool counting = Priv::ValueCheckBudget::countSize(value);
        value = QoreDataType::acceptsValue(value);
        if (element_type.hasType()) {
            if (counting) {
                # each element is counted before it is checked: an alternative that refuses the list at its first
                # element does not check the others
                value = map element_type.acceptsValue($1), value,
                    ++Priv::checks <= Priv::next_stop || Priv::check_budget.stop();
            } else {
                value = map element_type.acceptsValue($1), value;
            }
            # element conversion can make distinct elements equal
            checkConstraints(value);
        }
        return value;
    }

    #! Updates the element type
    /** @param element_type the new element type
        @param keep_name if @ref True, the type's name and display name are kept even if they were generated from its
        former element type, as for a type restored from its description, which gives its name

        @since DataProvider 3.11 \a keep_name
    */
    updateElementType(AbstractDataProviderType element_type, *bool keep_name) {
        checkChange("element type");
        setElementTypeIntern(element_type, keep_name);
    }

    #! Assigns the element type and updates the type information derived from it
    /** The %Qore type, the accepted and returned type hashes and the generated name all describe the element type,
        so they must be regenerated with it; otherwise the list would go on describing - and accepting - values of
        the element type it no longer has.

        A name or display name that was not generated from the element type was given explicitly, so it is kept.

        @param element_type the new element type
        @param keep_name if @ref True, the name and display name are kept

        @since DataProvider 3.8
    */
    private setElementTypeIntern(AbstractDataProviderType element_type, *bool keep_name) {
        # the element type is not guaranteed to be set; getDesc() allows for it as well
        if (self.element_type && get_object_unique_hash(self.element_type) == get_object_unique_hash(element_type)) {
            return;
        }
        # the name was generated either from the %Qore type or from the element type's name; regenerate it the
        # same way, so that a list named after the old element type is not left describing it
        bool qore_type_name = (name == type.getName());
        bool generated_name = qore_type_name
            || (self.element_type && name == getListTypeName(self.element_type));
        bool generated_display_name = (display_name == AbstractDataField::getDisplayName(name));
        # a type that a frozen type holds is shared as well (qore#7728)
        freezeHeld(element_type);
        self.element_type = element_type;
        if (element_type.getTags().dynamic) {
            setDynamicTag();
        }
        type = getQoreType(element_type, or_nothing_type);
        soft_type = (type.getName() =~ /^.?soft/);
        accept_type_hash = type.getAcceptTypeHash();
        return_type_hash = type.getReturnTypeHash();
        accept_type_hash_simple = type.getAcceptTypeHash(True);
        return_type_hash_simple = type.getReturnTypeHash(True);
        if (options."qore.no_null") {
            accept_type_hash -= "null";
            accept_type_hash_simple -= "null";
        }
        if (generated_name && !keep_name) {
            *Type qtype = element_type.getValueType();
            name = qore_type_name && !(qtype && Priv::has_no_list_type(type, qtype))
                ? type.getName()
                : getListTypeName(element_type);
            if (generated_display_name) {
                display_name = AbstractDataField::getDisplayName(name);
            }
        }
    }

    #! Returns the type name generated for a list of the given element type
    /** @param element_type the element type

        @return the type name generated for a list of \a element_type

        @since DataProvider 3.8
    */
    private string getListTypeName(AbstractDataProviderType element_type) {
        return sprintf("%slist<%s>", or_nothing_type ? "*" : "", element_type.getName());
    }

    #! Checks the info hash for required fields
    private static hash<QoreTypeInfo> checkInfo(hash<QoreTypeInfo> info) {
        if (!info.type) {
            info.type = AutoListType;
        } else if (info.type.getBaseTypeCode() != NT_LIST) {
            throw "DATA-PROVIDER-ERROR", sprintf("ListDataType cannot be created from type %y not compatible with "
                "'list'", info.type.getName());
        }
        if (!info.name) {
            info.name = info.type.getName();
        }
        return info;
    }

    #! Returns the underlying %Qore type for this type
    /** The name of a @ref hashdecl "hashdecl" that only the caller's code declares names no type here, or another one:
        the type is then an untyped list, and the element type checks the elements
    */
    private Type getQoreType(Type element_type, bool or_nothing) {
        return Priv::get_list_type(sprintf("%slist<%s>", or_nothing ? "*" : "", element_type.getName()), element_type,
            or_nothing ? AutoListOrNothingType : AutoListType);
    }

    #! Returns the underlying %Qore type for this type
    private Type getQoreType(AbstractDataProviderType element_type, bool or_nothing) {
        *Type qtype = element_type.getValueType();
        return qtype
            ? ListDataType::getQoreType(qtype, or_nothing)
            : (or_nothing ? AutoListOrNothingType : AutoListType);
    }

    #! Returns the element type; see AbstractDataProviderType::getHeld()
    private *list<object> getHeld() {
        return (element_type,);
    }

    #! Marks the types that the type holds as shared; see AbstractDataProviderType::freeze()
    private freezeImpl() {
        element_type.freeze();
    }
}
}

namespace Priv {
#! Returns the %Qore type of a list
/** @param name the name of the list type
    @param element_type the type of the elements
    @param untyped the type to return if there is no list type for the elements; see find_list_type()

    @throw UNKNOWN-TYPE see find_list_type()
*/
Type sub get_list_type(string name, Type element_type, Type untyped) {
    return find_list_type(name, element_type) ?? untyped;
}

#! Returns @ref True if the list type is untyped because there is no list type for the elements; see find_list_type()
bool sub has_no_list_type(Type list_type, Type element_type) {
    return list_type.getName() =~ /^\*?(soft)?list<auto>$/
        && !find_list_type(sprintf("list<%s>", element_type.getName()), element_type);
}

#! Returns the %Qore type of a list by its name
/** @param name the name of the list type
    @param element_type the type of the elements

    @return the list type; @ref nothing if the name of the element type names no type in this module, or another type
    than the one given, as a @ref hashdecl "hashdecl" of the caller's code can have the name of one of this module

    @throw UNKNOWN-TYPE the name of the list type cannot be used, although the name of the element type can, for example
    because it is too long or nested too deeply; if the name of the element type names no type here, these limits are
    not checked for the name of the list type
*/
*Type sub find_list_type(string name, Type element_type) {
    try {
        Type rv(name);
        if (*Type found = rv.getElementType()) {
            # a variable that always has a type; see assign_type_value()
            Type named = found;
            # types with different names are no other types of the same name: "any" is "auto" in the list type
            if (!named.isEqual(element_type) && named.getName() == element_type.getName()) {
                return;
            }
        }
        return rv;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "UNKNOWN-TYPE" && !is_type_name(element_type.getName())) {
            return;
        }
        rethrow;
    }
}

#! Returns @ref True if the name names a type in this module
bool sub is_type_name(string name) {
    try {
        new Type(name);
        return True;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "UNKNOWN-TYPE") {
            rethrow;
        }
    }
    return False;
}
}
