# -*- mode: qore; indent-tabs-mode: nil -*-
#! QoreUnionDataType class definition

/*  QoreUnionDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! A data provider type accepting any one of several alternative types.
public class QoreUnionDataType inherits AbstractDataProviderType {
    private {
        #! Union type alternatives in declaration order
        list<AbstractDataProviderType> types = ();

        #! Normalized type name
        string name;

        #! Any explicit display name and descriptions; otherwise they are generated from the alternatives
        *hash<NameDescInfo> name_desc;
    }

    private:internal {
        #! If every alternative is a plain type (see arePlain()); not set in a type that was deserialized, which is
        #! then checked like any other
        transient *bool plain;

        #! If an alternative is a union; not set in a type that was deserialized, which is then taken for one that has
        #! such an alternative
        /** It is set wherever the alternatives are set; a derived class changes them only with setUnionTypes(), as the
            results of such alternatives are otherwise kept after the call
        */
        transient *bool nested;

        #! The plain types by name; see arePlain()
        const PlainTypes = map {$1: AbstractDataProviderTypeMap{$1}}, (
            "int", "float", "number", "bool", "string", "date", "binary",
            "*int", "*float", "*number", "*bool", "*string", "*date", "*binary",
        );
    }

    #! creates the type
    /** @param typenames list of type names making up the union, in matching order
        @throw TYPE-ERROR fewer than two alternatives were provided
        @throw UNKNOWN-TYPE the name of the union, which has the names of all alternatives, has more than 16384 bytes
        @since DataProvider 3.5.1
        @since DataProvider 3.49 the name of the union has a limit
    */
    constructor(list<string> typenames) {
        if (typenames.size() < 2) {
            throw "TYPE-ERROR", sprintf("union types require at least two alternatives; got %y", typenames);
        }
        # the factory makes a new object for each name, and those for the plain names are plain types
        bool all_plain = True;
        foreach string typename in (typenames) {
            types += Priv::get_data_type(typename);
            all_plain = all_plain && exists PlainTypes{typename};
        }
        name = Priv::join_type_names(typenames);
        plain = all_plain;
        nested = QoreUnionDataType::haveUnion(types);
    }

    #! creates the type
    /** @param types list of data provider type alternatives, in matching order
        @param name_desc the display name and descriptions of the type (since DataProvider 3.8); any not given are
        generated from the alternatives; the \c name key is ignored, since the type name is always derived from the
        alternatives
        @throw TYPE-ERROR fewer than two alternatives were provided
        @throw UNKNOWN-TYPE the name of the union, which has the names of all alternatives, has more than 16384 bytes
        @since DataProvider 3.5.1
        @since DataProvider 3.49 the name of the union has a limit
    */
    constructor(list<AbstractDataProviderType> types, *hash<NameDescInfo> name_desc) {
        if (types.size() < 2) {
            throw "TYPE-ERROR", sprintf("union types require at least two alternatives; got %y", types);
        }
        self.types = types;
        list<string> names = map $1.getName(), types;
        name = Priv::join_type_names(names);
        self.name_desc = name_desc;
        plain = QoreUnionDataType::arePlain(types, names);
        nested = QoreUnionDataType::haveUnion(types);
    }

    #! Returns @ref True if every type is one that checks a single value without a check of another type
    /** These are the objects of the plain types in @ref AbstractDataProviderTypeMap themselves; the name only finds the
        one to compare with.  Another object of such a type can have a class or a conversion of its own that does
        anything in its check, so it is not one of them, whatever its name is.
    */
    private:internal static bool arePlain(list<AbstractDataProviderType> types, list<string> names) {
        return !exists (map True, types, $1 !== PlainTypes{names[$#]})[0];
    }

    #! Returns True if one of the types is a union
    private:internal static bool haveUnion(list<AbstractDataProviderType> types) {
        foreach AbstractDataProviderType type in (types) {
            if (type instanceof QoreUnionDataType) {
                return True;
            }
        }
        return False;
    }

    #! Returns the union alternatives
    /** @return the union alternatives in declaration order
        @since DataProvider 3.5.1
    */
    list<AbstractDataProviderType> getUnionTypes() {
        return types;
    }

    #! Returns a union of the same kind over the given alternatives
    /** Lets a caller rebuild a union after transforming its alternatives - applying a presentation overlay
        to each branch of a discriminated body, say - without knowing what kind of union it is holding.
        A subclass that carries more than its alternatives must override this to carry it across.

        @param types the replacement alternatives, in declaration order

        @return a union of the same kind over \a types

        @since DataProvider 3.7
    */
    QoreUnionDataType copyWithUnionTypes(list<AbstractDataProviderType> types) {
        return copyUnion(types);
    }

    #! Sets the alternatives of the union, replacing the alternatives it has
    /** A union restored from its description is created before its alternatives, so that an alternative that refers
        back to it, through other types, can be the union itself; see
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()"

        @param types the alternatives, in declaration order

        @return the union itself

        @throw TYPE-ERROR fewer than two alternatives were provided
        @throw UNKNOWN-TYPE the name of the union, which has the names of all alternatives, has more than 16384 bytes

        @since DataProvider 3.11
        @since DataProvider 3.49 the name of the union has a limit
    */
    QoreUnionDataType setUnionTypes(list<AbstractDataProviderType> types) {
        checkChange("types");
        if (types.size() < 2) {
            throw "TYPE-ERROR", sprintf("union types require at least two alternatives; got %y", types);
        }
        # the alternatives of a frozen union are shared as well (qore#7728)
        checkHeldList(types);
        list<string> names = map $1.getName(), types;
        string union_name = Priv::join_type_names(names);
        freezeHeldList(types);
        self.types = types;
        name = union_name;
        plain = QoreUnionDataType::arePlain(types, names);
        nested = QoreUnionDataType::haveUnion(types);
        return self;
    }

    #! Returns a union over the given alternatives with this union's descriptions and constraints
    private QoreUnionDataType copyUnion(list<AbstractDataProviderType> types) {
        QoreUnionDataType rv(types, name_desc);
        rv.setTypeConstraints(constraints);
        return rv;
    }

    #! Returns the type name
    /** @return the normalized union type name
        @since DataProvider 3.5.1
    */
    string getName() {
        return name;
    }

    #! Returns the type's display name
    /** @return the display name generated from the union type name
        @since DataProvider 3.5.1
    */
    string getDisplayName() {
        return name_desc.display_name ?? AbstractDataField::getDisplayName(getName());
    }

    #! Returns the type's short description
    /** @return a short description listing the accepted alternatives
        @since DataProvider 3.5.1
    */
    string getShortDescription() {
        return name_desc.short_desc ?? sprintf("Accepts one of: %s", (map $1.getName(), types).join(", "));
    }

    #! Returns the description
    /** @return a description listing the accepted alternatives
        @since DataProvider 3.5.1
    */
    string getDesc() {
        return name_desc.desc ?? sprintf("Union data type accepting one of: %s", (map $1.getName(), types).join(", "));
    }

    #! Returns a description of the type as a hash
    /** @param simple if @ref True, return simplified type names where supported by the alternatives
        @return a hash with a \c union_types key preserving alternative type metadata
        @since DataProvider 3.5.1
    */
    hash<DataTypeInfo> getInfo(*bool simple) {
        # one count for the description and one memo, as the parts below are made after the base method has ended; the
        # keys of the memo are the identities of types
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        bool first_part = Priv::open_type_parts(self);
        on_exit if (first_part) {
            remove Priv::iroot;
            remove Priv::imap;
            remove Priv::itrunc;
            remove Priv::union_results;
        }
        *string key = Priv::get_finished_key(self, simple);
        if (key) {
            *hash<DataTypeInfo> cached = Priv::imap{key};
            if (cached) {
                return cached;
            }
        }
        int trunc0 = Priv::itrunc ?? 0;
        hash<DataTypeInfo> rv = AbstractDataProviderType::getInfo(simple);
        # a reference in a type graph description describes nothing else
        if (rv.type_ref) {
            return rv;
        }
        list<hash<DataTypeInfo>> union_types = ();
        # a loop statement, so that a description in progress can be cancelled at each alternative
        foreach AbstractDataProviderType type in (types) {
            push union_types, type.getInfo(simple);
        }
        rv.union_types = union_types;
        # only a description in which no type was truncated by a cycle is the same on each path
        if (key && (Priv::itrunc ?? 0) == trunc0) {
            Priv::imap{key} = rv;
        }
        return rv;
    }

    #! Returns the base type for the type, if any
    /** @return @ref NOTHING because a union has no single native Qore type
        @since DataProvider 3.5.1
    */
    *Type getValueType() {
        # A union has no single native Qore Type.
    }

    #! Returns the subtype (for lists or hashes) if there is only one
    /** @return the shared element type when every alternative has the same element type, otherwise @ref NOTHING
        @since DataProvider 3.5.1
    */
    *AbstractDataProviderType getElementType() {
        # as in getBaseTypeName(), but never kept for a whole description
        bool first_union = False;
        if (nested !== False && !exists Priv::union_elements) {
            Priv::union_elements = {};
            first_union = True;
        }
        on_exit if (first_union) {
            remove Priv::union_elements;
        }
        *AbstractDataProviderType rv;
        foreach AbstractDataProviderType type in (types) {
            *AbstractDataProviderType etype = type instanceof QoreUnionDataType
                ? Priv::ask_union_element_type(type)
                : type.getElementType();
            if (!etype) {
                return;
            }
            if (!rv) {
                rv = etype;
            } else if (rv.getName() != etype.getName()) {
                return;
            }
        }
        return rv;
    }

    #! Returns the fields of the data structure; if any
    /** @return @ref NOTHING because a union cannot expose one reliable field set
        @since DataProvider 3.5.1
    */
    *hash<string, AbstractDataField> getFields() {
        # A union cannot expose a single reliable field set.
    }

    #! Returns the base type name for the type; must be a standard Qore base type name
    /** @return the common non-null base type name, or \c all when alternatives have different base types
        @since DataProvider 3.5.1
    */
    string getBaseTypeName() {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        *string rv;
        foreach AbstractDataProviderType type in (types) {
            string base_type = type instanceof QoreUnionDataType
                ? Priv::ask_union_name(type)
                : type.getBaseTypeName();
            if (base_type == "nothing" || base_type == "null") {
                continue;
            }
            if (!rv) {
                rv = base_type;
            } else if (rv != base_type) {
                return "all";
            }
        }
        return rv ?? "all";
    }

    #! Returns the base type code for the type
    /** @return the common non-null base type code, or \c NT_ALL when alternatives have different base types
        @since DataProvider 3.5.1
    */
    int getBaseTypeCode() {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        *int rv;
        foreach AbstractDataProviderType type in (types) {
            *hash<string, bool> codes = type instanceof QoreUnionDataType
                ? Priv::ask_union_types(type, "getValueTypeCodes")
                : type.getValueTypeCodes();
            foreach hash<auto> i in (codes.pairIterator()) {
                int code = i.key.toInt();
                if (code == NT_NOTHING || code == NT_NULL) {
                    continue;
                }
                if (!exists rv) {
                    rv = code;
                } else if (rv != code) {
                    return NT_ALL;
                }
            }
        }
        return rv ?? NT_ALL;
    }

    #! Returns a hash of native base type code keys where no translations are performed; keys are type codes
    /** @return a merged hash of native base type codes accepted directly by any alternative
        @since DataProvider 3.5.1
    */
    *hash<string, bool> getDirectTypeHash() {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        hash<string, bool> rv;
        foreach AbstractDataProviderType type in (types) {
            rv += type instanceof QoreUnionDataType
                ? Priv::ask_union_types(type, "getDirectTypeHash")
                : type.getDirectTypeHash();
        }
        return rv;
    }

    #! Returns the codes of the types of the values that the alternatives have; keys are type codes
    /** @since DataProvider 3.66
    */
    *hash<string, bool> getValueTypeCodes() {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        hash<string, bool> rv;
        foreach AbstractDataProviderType type in (types) {
            rv += type instanceof QoreUnionDataType
                ? Priv::ask_union_types(type, "getValueTypeCodes")
                : type.getValueTypeCodes();
        }
        return rv;
    }

    #! Returns True if this type is a list
    /** @return @ref True when all non-null alternatives share the list base type
        @since DataProvider 3.5.1
    */
    bool isList() {
        return getBaseTypeCode() == NT_LIST;
    }

    #! Returns True if the type must have a value
    /** @return @ref True if the union does not accept @ref nothing
        @since DataProvider 3.5.1
    */
    bool isMandatory() {
        return !isOrNothingType();
    }

    #! Returns True if the type also accepts @ref nothing
    /** @return @ref True if any alternative accepts @ref nothing
        @since DataProvider 3.5.1

        @note Each alternative is asked directly rather than looking for
        @ref Qore::NT_NOTHING "NT_NOTHING" in @ref getDirectTypeHash().  That hash reports the base type
        code of an alternative's *value* — \c "*string" contributes @ref Qore::NT_STRING "NT_STRING" and
        nothing else — so it can never show that an alternative is optional, and a union of optional
        alternatives reported itself as mandatory.
    */
    bool isOrNothingType() {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        foreach AbstractDataProviderType type in (types) {
            if (type instanceof QoreUnionDataType
                ? Priv::ask_union_flag(type)
                : type.isOrNothingType()) {
                return True;
            }
        }
        return False;
    }

    #! Returns a hash of types accepted by this type; keys are type names
    /** @param simple if @ref True, return simplified type names where supported by the alternatives
        @return the merged accepted type-name hash for all alternatives
        @since DataProvider 3.5.1
    */
    hash<string, bool> getAcceptTypeHash(*bool simple) {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        hash<string, bool> rv;
        foreach AbstractDataProviderType type in (types) {
            rv += type instanceof QoreUnionDataType
                ? Priv::ask_union_types(type, simple ? "getAcceptTypeHash-simple" : "getAcceptTypeHash")
                : type.getAcceptTypeHash(simple);
        }
        return rv;
    }

    #! Returns a hash of types returned by this type; keys are type names
    /** @param simple if @ref True, return simplified type names where supported by the alternatives
        @return the merged returned type-name hash for all alternatives
        @since DataProvider 3.5.1
    */
    hash<string, bool> getReturnTypeHash(*bool simple) {
        # an alternative that is a union is asked once, also if several unions refer to it
        bool first_union = False;
        if (nested !== False) {
            first_union = Priv::open_union_results();
        }
        on_exit if (first_union) {
            remove Priv::union_results;
        }
        hash<string, bool> rv;
        foreach AbstractDataProviderType type in (types) {
            rv += type instanceof QoreUnionDataType
                ? Priv::ask_union_types(type, simple ? "getReturnTypeHash-simple" : "getReturnTypeHash")
                : type.getReturnTypeHash(simple);
        }
        return rv;
    }

    #! Returns True if values of the argument type can be assigned to this type
    /** @param t the type of the values

        @return @ref True if every value of \a t can be assigned to one of the alternatives: for a union, if each of
        its alternatives can be assigned to one of the alternatives of this type; otherwise if one of the alternatives
        of this type can be assigned from \a t

        @throw TYPE-COMPARISON-ERROR more than 16384 alternatives of unions would have to be compared for the result;
        this includes the unions in the fields and alternatives of the two types

        @since DataProvider 3.14
        @since DataProvider 3.49 the number of alternatives compared has a limit
    */
    bool isAssignableFrom(AbstractDataProviderType t) {
        bool outer = Priv::open_type_comparison();
        on_exit if (outer) {
            if (Priv::type_comparison.own_identities) {
                remove Priv::type_identities;
            }
            remove Priv::type_comparison;
        }
        string pair = Priv::get_type_pair(self, t);
        *bool known = Priv::type_comparison.results{pair};
        if (exists known) {
            return known;
        }
        # any other return refuses the pair
        bool accepted = False;
        int mark = Priv::type_comparison.accepted.size();
        # inline here and below, as a call can fail at the stack limit
        on_error {
            while ((elements Priv::type_comparison.accepted) > mark) {
                string forgotten = pop Priv::type_comparison.accepted;
                remove Priv::type_comparison.results{forgotten};
            }
        }
        on_success if (accepted) {
            Priv::accept_type_pair(pair);
        } else {
            while ((elements Priv::type_comparison.accepted) > mark) {
                string forgotten = pop Priv::type_comparison.accepted;
                remove Priv::type_comparison.results{forgotten};
            }
            Priv::type_comparison.results{pair} = False;
        }
        if (t instanceof QoreUnionDataType) {
            foreach AbstractDataProviderType other in (cast<QoreUnionDataType>(t).getUnionTypes()) {
                if (!isAssignableFrom(other)) {
                    return False;
                }
            }
            return accepted = True;
        }
        foreach AbstractDataProviderType type in (types) {
            if (++Priv::type_comparison.alternatives > Priv::MaxComparedAlternatives) {
                Priv::refuse_type_comparison(self);
            }
            if (type.isAssignableFrom(t)) {
                return accepted = True;
            }
        }
        return False;
    }

    #! Returns True if values of the argument type can be assigned to this type
    /** @param t the type of the values

        @return @ref True if one of the alternatives of this type can be assigned from \a t

        @since DataProvider 3.14
    */
    bool isAssignableFrom(Type t) {
        bool outer = Priv::open_type_comparison();
        on_exit if (outer) {
            if (Priv::type_comparison.own_identities) {
                remove Priv::type_identities;
            }
            remove Priv::type_comparison;
        }
        string pair = Priv::get_type_pair(self, t);
        *bool known = Priv::type_comparison.results{pair};
        if (exists known) {
            return known;
        }
        # any other return refuses the pair
        bool accepted = False;
        int mark = Priv::type_comparison.accepted.size();
        # inline here and below, as a call can fail at the stack limit
        on_error {
            while ((elements Priv::type_comparison.accepted) > mark) {
                string forgotten = pop Priv::type_comparison.accepted;
                remove Priv::type_comparison.results{forgotten};
            }
        }
        on_success if (accepted) {
            Priv::accept_type_pair(pair);
        } else {
            while ((elements Priv::type_comparison.accepted) > mark) {
                string forgotten = pop Priv::type_comparison.accepted;
                remove Priv::type_comparison.results{forgotten};
            }
            Priv::type_comparison.results{pair} = False;
        }
        foreach AbstractDataProviderType type in (types) {
            if (type.isAssignableFrom(t)) {
                return accepted = True;
            }
        }
        return False;
    }

    #! Checks a single value that is not a part of another value with plain alternatives, whose checks are not counted
    private:internal auto acceptsPlainValue(auto value) {
        *hash<ExceptionInfo> last_exception;
        foreach AbstractDataProviderType type in (types) {
            try {
                auto rv = type.acceptsValue(value);
                if (constraints) {
                    checkConstraintsForInput(value, rv,
                        DataProviderAllowedValueKeys::resolveNumberFormat(type, value, rv));
                }
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                if (AbstractDataProviderType::isAlternativeCheckFailure(ex.err)) {
                    rethrow;
                }
                last_exception = ex;
            }
        }
        throwNoMatch(value, last_exception);
    }

    #! Raises the error for a value that no alternative accepts
    private:internal throwNoMatch(auto value, *hash<ExceptionInfo> last_exception) {
        throw "TYPE-VALUE-ERROR", sprintf("value of type %y does not match union type %y%s",
            exists value ? value.type() : "nothing", getName(),
            last_exception ? sprintf("; last error: %s", last_exception.desc) : "");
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
            rv = QoreUnionDataType::acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            Priv::ValueCheckBudget::finishCurrent();
            rethrow;
        }
        Priv::ValueCheckBudget::finishCurrent();
        return rv;
    }

    #! Returns the value if the value can be assigned to any alternative type
    /** @param value value to validate
        @return the value accepted by the first matching alternative
        @throw TYPE-VALUE-ERROR no alternative accepts \a value
        @throw SCHEMA-CHECK-LIMIT-ERROR the check was ended, as it needs too many checks in the alternatives of unions;
        see @ref dataprovider_check_limit
        @since DataProvider 3.5.1
    */
    auto acceptsValue(auto value) {
        if (!Priv::checked_value) {
            # a single value has no parts, and plain alternatives check nothing else, so there is nothing to count
            # (the conversion of an object can run any code)
            if (plain && !(value instanceof list<auto> || value instanceof hash<auto> || value instanceof object)
                && !constraints.exclusive_union && !constraints.discriminator) {
                return acceptsPlainValue(value);
            }
            return acceptsOutermostValue(value);
        }
        if (constraints.discriminator) {
            if (!exists value && isOrNothingType()) {
                return;
            }
            # the discriminator selects the only alternative that can accept the value
            if (value.typeCode() != NT_HASH || value{constraints.discriminator}.typeCode() != NT_STRING) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y expects a hash with string discriminator %y",
                    getName(), constraints.discriminator);
            }
            *int index = constraints.discriminator_mapping{value{constraints.discriminator}};
            if (!exists index) {
                throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept discriminator %y value %y; expected "
                    "one of %y", getName(), constraints.discriminator, value{constraints.discriminator},
                    keys constraints.discriminator_mapping);
            }
            auto rv = types[index].acceptsValue(value);
            checkConstraintsForInput(value, rv,
                DataProviderAllowedValueKeys::resolveNumberFormat(types[index], value, rv));
            return rv;
        }
        if (constraints.exclusive_union) {
            return acceptsValueExclusive(value);
        }
        *hash<ExceptionInfo> last_exception;
        # each alternative is counted here and not by the budget, see ValueCheckAccess::getMode() and useAlternative():
        # the calls would cost more than the check of a small value
        Priv::ValueCheckBudget budget = Priv::check_budget
            ?? cast<Priv::ValueCheckBudget>(Priv::ValueCheckBudget::getCurrent());
        bool parts = value instanceof list<auto> || value instanceof hash<auto>;
        bool counting = parts || Priv::alternatives || Priv::nested;
        int start = Priv::checks;
        int cost;
        if (counting) {
            cost = 1 + ++Priv::alternatives / Priv::LevelsPerCheck
                + (parts ? (elements value) / Priv::PartsPerCheck : 0);
        } else {
            ++Priv::nested;
        }
        on_exit if (!counting) {
            --Priv::nested;
        } else if (Priv::part_limits) {
            budget.leave(ValueCheckAccess::Counted);
        } else {
            --Priv::alternatives;
        }
        foreach AbstractDataProviderType type in (types) {
            if (counting
                && ((Priv::checks += cost) > Priv::next_stop || Priv::checks - start > Priv::BaseChecks)) {
                budget.stopAlternative(start, value);
            }
            try {
                auto rv = type.acceptsValue(value);
                if (constraints) {
                    checkConstraintsForInput(value, rv,
                        DataProviderAllowedValueKeys::resolveNumberFormat(type, value, rv));
                }
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                if (Priv::next_stop < 0 || AbstractDataProviderType::isAlternativeCheckFailure(ex.err)) {
                    rethrow;
                }
                last_exception = ex;
            }
        }

        throwNoMatch(value, last_exception);
    }

    #! Returns the example value of the first alternative that has one
    /** An example of any other kind would be converted by the alternative accepting it, so it would not describe a
        value of the type

        @param emap a hash to ensure that examples are only produced once
        @param fname any field context for the value

        @return the example value of the first alternative that has one, if any
    */
    private auto getExampleValueImpl(*hash<string, bool> emap, *string fname) {
        foreach AbstractDataProviderType type in (types) {
            try {
                auto rv = type.getExampleValue(emap, fname);
                if (exists rv) {
                    # The union can impose additional constraints, including exactly-one matching.
                    return acceptsValue(rv);
                }
            } catch (hash<ExceptionInfo> ex) {
                # Try the next member if this candidate does not satisfy the complete union.
            }
        }
    }

    #! Accepts a value that exactly one alternative accepts
    /** @param value the value to accept

        @return the value as accepted by the only alternative accepting it

        @throw TYPE-VALUE-ERROR no alternative or more than one alternative accepts the value

        @since DataProvider 3.8
    */
    private auto acceptsValueExclusive(auto value) {
        # as in JSON Schema, an alternative matches a value of its own kind; a soft alternative that would accept
        # the value only by converting it is considered only if no alternative accepts the value's kind
        list<AbstractDataProviderType> candidates = select types, QoreUnionDataType::acceptsKind($1, value);
        if (!candidates) {
            candidates = types;
        }
        *hash<ExceptionInfo> last_exception;
        list<string> matched = ();
        auto rv;
        *string matched_fmt;
        # each alternative is counted here and not by the budget, see ValueCheckAccess::getMode() and useAlternative():
        # the calls would cost more than the check of a small value
        Priv::ValueCheckBudget budget = Priv::check_budget
            ?? cast<Priv::ValueCheckBudget>(Priv::ValueCheckBudget::getCurrent());
        bool parts = value instanceof list<auto> || value instanceof hash<auto>;
        bool counting = parts || Priv::alternatives || Priv::nested;
        int start = Priv::checks;
        int cost;
        if (counting) {
            cost = 1 + ++Priv::alternatives / Priv::LevelsPerCheck
                + (parts ? (elements value) / Priv::PartsPerCheck : 0);
        } else {
            ++Priv::nested;
        }
        on_exit if (!counting) {
            --Priv::nested;
        } else if (Priv::part_limits) {
            budget.leave(ValueCheckAccess::Counted);
        } else {
            --Priv::alternatives;
        }
        foreach AbstractDataProviderType type in (candidates) {
            if (counting
                && ((Priv::checks += cost) > Priv::next_stop || Priv::checks - start > Priv::BaseChecks)) {
                budget.stopAlternative(start, value);
            }
            try {
                auto accepted = type.acceptsValue(value);
                if (!matched) {
                    rv = accepted;
                    matched_fmt = DataProviderAllowedValueKeys::resolveNumberFormat(type, value, accepted);
                }
                push matched, type.getName();
            } catch (hash<ExceptionInfo> ex) {
                if (Priv::next_stop < 0 || AbstractDataProviderType::isAlternativeCheckFailure(ex.err)) {
                    rethrow;
                }
                last_exception = ex;
            }
        }
        if (matched.size() == 1) {
            checkConstraintsForInput(value, rv, matched_fmt);
            return rv;
        }
        string value_type = exists value ? value.type() : "nothing";
        if (matched) {
            throw "TYPE-VALUE-ERROR", sprintf("value of type %y matches more than one alternative of union type %y, "
                "which accepts exactly one: %y", value_type, getName(), matched);
        }
        throw "TYPE-VALUE-ERROR", sprintf("value of type %y does not match union type %y%s", value_type, getName(),
            last_exception ? sprintf("; last error: %s", last_exception.desc) : "");
    }

    #! Returns True if the given type accepts values of the given value's kind without converting them
    /** @param type the type
        @param value the value

        @return @ref True if the type accepts values of the value's kind without converting them; as in JSON, an
        integer is also a number
    */
    private static bool acceptsKind(AbstractDataProviderType type, auto value) {
        *hash<string, bool> codes = type.getValueTypeCodes();
        if (!codes || codes{NT_ALL}) {
            return True;
        }
        int tc = value.typeCode();
        return codes{tc} || (tc == NT_INT && (codes{NT_FLOAT} || codes{NT_NUMBER}));
    }

    #! Returns a "soft" type equivalent to the current type
    /** @return a union whose alternatives are the soft equivalents of this union's alternatives
        @since DataProvider 3.5.1
    */
    AbstractDataProviderType getSoftType() {
        return copyUnion(AbstractDataProviderType::getSoftTypesShared(types));
    }

    #! Returns an "or nothing" type equivalent to the current type
    /** @return a union whose alternatives accept @ref nothing
        @since DataProvider 3.5.1
    */
    AbstractDataProviderType getOrNothingType() {
        if (isOrNothingType()) {
            return self;
        }
        return copyUnion(map $1.getOrNothingType(), types);
    }

    #! Returns a mandatory (i.e. not "or nothing") type equivalent to the current type
    /** @return a union whose alternatives are mandatory
        @since DataProvider 3.5.1
    */
    AbstractDataProviderType getMandatoryType() {
        if (!isOrNothingType()) {
            return self;
        }
        return copyUnion(map $1.getMandatoryType(), types);
    }

    #! Returns the alternatives; see AbstractDataProviderType::getHeld()
    private *list<object> getHeld() {
        return types;
    }

    #! Marks the types that the type holds as shared; see AbstractDataProviderType::freeze()
    private freezeImpl() {
        map $1.freeze(), types;
    }
}
}
