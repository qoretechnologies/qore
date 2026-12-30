# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore HashDeclDataType class definition

/** HashDeclDataType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! describes a data type based on a hashdecl
public class HashDeclDataType inherits QoreDataType {
    private {
        #! the typed hash; shared with the type when it is frozen (see shareHeldValues())
        TypedHash hd;
        #! @ref True if nothing but the hashdecl was given when the type was created
        transient bool declared_only = False;
    }

    #! Marks the typed hash and the Qore type that the type holds as shared; see
    #! AbstractDataProviderType::shareHeldValues()
    /** @since DataProvider 3.28
    */
    private shareHeldValues() {
        QoreDataType::shareHeldValues();
        # an immutable value, which every caller of a registry of the type gets with it (qore#8992)
        SandboxManager::shareObject(hd, False);
    }

    #! creates the object from the TypedHash
    constructor(TypedHash hd, *hash<auto> options, *hash<auto> tags, *hash<auto> default_value,
            *hash<NameDescInfo> attr) : QoreDataType(hd.getType(), options, tags, default_value, attr) {
        self.hd = hd;
        # an object of a class derived from TypedHash can describe the hashdecl in another way
        declared_only = !options && !exists tags && !exists default_value && !attr
            && !Priv::is_derived_typed_hash(hd);
    }

    #! creates the object from a TypedHash Type
    constructor(Type type, *hash<auto> options, *hash<auto> tags, *hash<auto> default_value,
            *hash<NameDescInfo> attr) : QoreDataType(type, options, tags, default_value, attr) {
        hd = type.getTypedHash();
        # isAsDeclared() looks at the class of the type itself
        declared_only = !options && !exists tags && !exists default_value && !attr;
    }

    #! Returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type; a member that is not given gets its initial value, if it has one,
        and otherwise has no value

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type: it is not a hash, or the value of a member has
        the wrong type
        @throw HASHDECL-INIT-ERROR the value has a key that is not a member of the hashdecl
    */
    auto acceptsValue(auto value) {
        if (!exists value || value === NULL) {
            return QoreDataType::acceptsValue(value);
        }
        if (value.typeCode() != NT_HASH) {
            throw "TYPE-VALUE-ERROR", sprintf("type %y expects a hash, but got type %y instead", getName(),
                value.type());
        }
        # the values given are checked and converted here, as the cast below also runs the initializers of the members
        # that are not given, and an error raised by an initializer is an error in its code, not a refused value; the
        # converted values are cast, so the initializers of hashdecls in member values do not run twice; a key that
        # is not a member is refused by the cast
        hash<auto> checked = {};
        foreach hash<auto> i in (value.pairIterator()) {
            *TypedHashMember info = findMember(i.key);
            if (!info) {
                checked{i.key} = i.value;
                continue;
            }
            # a variable that always has a type; see assign_type_value()
            TypedHashMember member = info;
            try {
                Type member_type = member.getType();
                # a call resolved at run time is refused for a sandboxed Program that cannot use reflection; whether a
                # sandbox governs the code does not tell, as the restrictions also apply to a trusted call
                checked{i.key} = get_parse_options() & PO_NO_REFLECTION
                    ? Priv::assign_type_value(member_type, i.value)
                    : member_type.acceptsValue(i.value);
            } catch (hash<ExceptionInfo> ex) {
                # an error raised in user code, such as the initializer of a hashdecl in the member value, is not a
                # refusal of the value; the check of the value itself raises the error in the type check
                if (ex.err != "RUNTIME-TYPE-ERROR" || ex.callstack[0].type == "user") {
                    rethrow;
                }
                rethrow "TYPE-VALUE-ERROR", sprintf("key %y of hashdecl %y: %s", i.key, hd.getName(), ex.desc),
                    ex.arg;
            }
        }
        return hd.doCast(checked);
    }

    #! Returns the member of the hashdecl or of a hashdecl that it inherits, if any
    private *TypedHashMember findMember(string name) {
        # a variable that always has a type; see assign_type_value()
        TypedHash t = hd;
        while (True) {
            try {
                return t.getMember(name);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "UNKNOWN-MEMBER") {
                    rethrow;
                }
            }
            *TypedHash parent = t.getParentTypedHash();
            if (!parent) {
                return;
            }
            t = parent;
        }
    }

    #! Returns True if this type can be assigned from values of the argument type
    /** @note objects of this type are only compatible if their fields are compatible; if either side is a hash
        without declared fields, then they are compatible

        @throw TYPE-COMPARISON-ERROR more than 16384 alternatives of unions would have to be compared for the result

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
        on_success if (!accepted) {
            while ((elements Priv::type_comparison.accepted) > mark) {
                string forgotten = pop Priv::type_comparison.accepted;
                remove Priv::type_comparison.results{forgotten};
            }
            Priv::type_comparison.results{pair} = False;
        }
        # a recursive hashdecl compares a pair of types again while the pair is being compared; the pair is assignable as
        # far as the comparison in progress goes, so that the comparison of two recursive types terminates
        Priv::accept_type_pair(pair);
        *hash<string, AbstractDataField> other_fields = t.getFields();
        *hash<string, AbstractDataField> self_fields = getFields();
        if (self_fields && other_fields) {
            foreach AbstractDataField field in (self_fields.iterator()) {
                string key = field.getName();
                *AbstractDataField other_field = remove other_fields{key};
                if (!other_field) {
                    if (!field.isMandatory()) {
                        continue;
                    } else {
                        return False;
                    }
                }
                if (!field.getType().isAssignableFrom(other_field.getType())) {
                    return False;
                }
            }
            if (other_fields) {
                return False;
            }
        }
        return accepted = QoreDataType::isAssignableFrom(t);
    }

    #! Returns the fields of the data structure; if any
    /** @return the fields of the hashdecl, with the members of the hashdecls that it inherits first

        @since DataProvider 3.64 the members of inherited hashdecls are included
    */
    *hash<string, AbstractDataField> getFields() {
        string name = getName();
        return map {
            $1.getName(): new QoreDataField($1.getName(), sprintf("hashdecl %y member %y", name, $1.getName()),
                soft_type ? Priv::get_data_type($1.getType()).getSoftType() : $1.getType(), $1.getDefaultValue()),
        }, Priv::get_hashdecl_members(hd);
    }

    #! Returns information on fields supported
    /** @return the descriptions of the fields; a mandatory field without a default value has the attribute
        \c qore_optional_member (see @ref DataProvider::DataFieldInfo::attr "DataFieldInfo::attr"), as the type accepts
        a value without it
    */
    *hash<string, hash<DataFieldInfo>> getFieldInfo() {
        hash<string, hash<DataFieldInfo>> rv = QoreDataType::getFieldInfo() ?? {};
        foreach string name in (keys rv) {
            if (rv{name}.type.mandatory && !exists rv{name}.default_value) {
                rv{name}.attr = Priv::get_optional_member_attributes(rv{name}.attr);
            }
        }
        return rv;
    }

    #! Returns the given field, if present, or @ref nothing if not
    *AbstractDataField getField(string name) {
        *TypedHashMember info = findMember(name);
        if (!info) {
            return;
        }
        # a variable that always has a type; see assign_type_value()
        TypedHashMember member = info;
        return new QoreDataField(name, NOTHING, member.getType(), member.getDefaultValue());
    }

    #! Returns @ref True if the hashdecl alone describes the type
    /** @return @ref True if the type has only what its hashdecl declares, so that any other type made from the same
        hashdecl alone is described in the same way; @ref False if it was given options, tags, a default value, texts,
        constraints, a path or a schema identity of its own, or was deserialized

        @since DataProvider 3.64
    */
    bool isAsDeclared() {
        return declared_only && !own_class && !options && !exists tags && !exists constraints && !path && !schema_identity;
    }

    #! Returns the TypedHash backing the type
    TypedHash getTypedHash() {
        return hd;
    }

    #! Returns a "soft" type equivalent to the current type
    /** @return a "soft" type equivalent to the current type
    */
    AbstractDataProviderType getSoftType() {
        # hold a conversion scope and publish this type before converting fields, so that a type shared by more
        # than one field is converted once and a recursive edge resolves to this object; see
        # AbstractDataProviderType::getSoftTypeShared()
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        HashDataType rv = getRecordType(or_nothing_type, getName());
        Priv::publish_hashdecl_soft_type(self, rv);
        map rv.addField($1.getSoftType()), getFields().iterator();
        return rv;
    }

    #! Returns an "or nothing" type equivalent to the current type
    /** @return an "or nothing" type equivalent to the current type, with "or nothing" types for its fields

        @note The type of a hashdecl that refers to itself gives a type that refers to itself

        @since DataProvider 3.64 the type returned accepts @ref nothing and keeps the tags, the default value and the
        constraints
    */
    AbstractDataProviderType getOrNothingType() {
        # a hashdecl that refers to itself has a new type object at each reference
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        bool outermost = !Priv::or_nothing_types;
        on_exit if (outermost) {
            remove Priv::or_nothing_types;
        }
        string key = Priv::get_described_identity(self);
        if (*AbstractDataProviderType converted = Priv::or_nothing_types{key}) {
            return converted;
        }
        string name = getName();
        HashDataType rv = getRecordType(True, name =~ /^\*/ ? name : "*" + name);
        # known before the fields are converted, so that a field that leads back here gets this type
        Priv::or_nothing_types{key} = rv;
        map rv.addField($1.getOrNothingType()), getFields().iterator();
        return rv;
    }

    #! Returns a record type without fields that has the options, tags, default value and constraints of this type
    private HashDataType getRecordType(bool or_nothing, string name) {
        # a type that is made optional supports no options: with options, a mandatory one is made and then converted
        HashDataType rv = or_nothing && options
            ? cast<HashDataType>((new HashDataType(AutoHashType, name, options, tags, default_value)).getOrNothingType())
            : new HashDataType(or_nothing ? AutoHashOrNothingType : AutoHashType, name, options, tags, default_value);
        # the constraints are set on a copy
        return constraints ? cast<HashDataType>(rv.copyWithConstraints(constraints)) : rv;
    }
}
}
