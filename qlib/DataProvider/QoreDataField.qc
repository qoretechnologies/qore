# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreDataField class definition

/* QoreDataField.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
public class QoreDataField inherits AbstractDataField {
    private {
        #! Name of the field
        string name;

        #! Display name of the field
        string display_name;

        #! Short description of the field
        *string short_desc;

        #! description of the field
        *string desc;

        #! field type
        AbstractDataProviderType type;

        #! Example value for the field
        auto example_value;
    }

    #! creates the field from the argument
    constructor(hash<auto> h) {
        if (!h.name && h.display_name) {
            h.name = AbstractDataField::getNameFromDisplayName(h.display_name);
        }
        checkString(False, h, "name", "desc");
        checkString(False, h, "display_name", "short_desc");
        checkHash(False, h, "attr");
        if (h.type instanceof Qore::Reflection::Type) {
            type = Priv::get_data_type(h.type);
        } else if (h.type instanceof AbstractDataProviderType) {
            type = h.type;
        } else if (h.type instanceof hash<DataTypeInfo>) {
            type = Priv::get_data_type(h.type);
        } else {
            throw "QORE-DATA-FIELD-ERROR", sprintf("missing or invalid key \"type\"; expecting type \"Type\" or "
                "\"AbstractDataProviderType\"; got %y instead (hash: %y)", h.type.fullType(), h);
        }
        name = h.name;
        desc = h.desc;
        display_name = h.display_name ?? AbstractDataField::getDisplayName(name);
        short_desc = h.short_desc ?? AbstractDataField::getShortDescription(desc);
        if (exists h.default_value) {
            setDefaultValue(h.default_value);
        }
        if (exists h.allowed_values) {
            setAllowedValues(h.allowed_values, h.allowed_values_creatable);
        }
        if (exists h.element_allowed_values) {
            setElementAllowedValues(h.element_allowed_values, h.element_allowed_values_creatable);
        }
        if (exists h.example_value) {
            example_value = type.acceptsValue(h.example_value);
        }
        if (exists h.remote_default_value) {
            setRemoteDefaultValue(h.remote_default_value);
        }
        if (h.allowed_values_creatable) {
            allowed_values_creatable = True;
            if (allowed_values_map) {
                remove allowed_values_map;
            }
        }
        if (h.element_allowed_values_creatable) {
            element_allowed_values_creatable = True;
            if (element_allowed_values_map) {
                remove element_allowed_values_map;
            }
        }
        if (h.attr) {
            attr += h.attr;
        }
        # Some field definitions use the action option spelling at the top level.
        if (h.sensitive) {
            attr.sensitive = True;
        }
        if (h.sensitive_entries) {
            attr.sensitive_entries = h.sensitive_entries;
        }
    }

    #! creates the field from the argument
    constructor(Qore::Reflection::TypedHashMember mem) {
        name = mem.getName();
        display_name = AbstractDataField::getDisplayName(name);
        # the type must be set before the default value, which is checked against it
        type = Priv::get_data_type(mem.getType());
        if (exists (auto dv = mem.getDefaultValue())) {
            setDefaultValue(dv);
        }
    }

    #! creates the field from the arguments
    constructor(string name, *string desc, Type type, auto default_value, *softlist<auto> allowed_values,
            *bool allowed_values_creatable) {
        self.name = name;
        display_name = AbstractDataField::getDisplayName(name);
        if (desc) {
            self.desc = desc;
            short_desc = AbstractDataField::getShortDescription(desc);
        }
        self.type = Priv::get_data_type(type);
        if (exists default_value) {
            setDefaultValue(default_value);
        }
        if (exists allowed_values) {
            setAllowedValues(allowed_values, allowed_values_creatable);
        }
        if (allowed_values_creatable) {
            self.allowed_values_creatable = True;
        }
    }

    #! creates the field from the arguments
    constructor(string name, *string desc, AbstractDataProviderType type, auto default_value,
            *softlist<auto> allowed_values, *bool allowed_values_creatable) {
        self.name = display_name = name;
        self.desc = short_desc = desc;
        self.type = type;
        if (exists default_value) {
            setDefaultValue(default_value);
        }
        if (exists allowed_values) {
            setAllowedValues(allowed_values, allowed_values_creatable);
        }
        if (allowed_values_creatable) {
            self.allowed_values_creatable = True;
        }
    }

    #! returns the name of the field
    string getName() {
        return name;
    }

    #! Returns the display name of the field
    string getDisplayName() {
        # display_name can be NOTHING if it's been deserialized from a previous version of the class
        return display_name ?? name;
    }

    #! Returns the short description, if any
    *string getShortDescription() {
        return short_desc;
    }

    #! returns the description, if any
    *string getDescription() {
        return desc;
    }

    #! returns the type of the field
    AbstractDataProviderType getType() {
        return type;
    }

    #! adds a string to the description
    /** @param separator string to add first if there is already a description
        @param new_desc the new string to add to the description
    */
    appendDescription(string separator, string new_desc) {
        checkChange();
        if (desc) {
            desc += separator;
        }
        desc += new_desc;
    }

    #! returns a field with a "soft" type equivalent to the current type
    /** @return a field with a "soft" type equivalent to the current type
    */
    AbstractDataField getSoftType() {
        return getNewFieldType(AbstractDataProviderType::getSoftTypeShared(type));
    }

    #! returns a field with an "or nothing" type equivalent to the current type
    /** @return a field with an "or nothing" type equivalent to the current type

        @note The \c "required" attribute is cleared on the returned field.  A field that may be omitted is
        not required, however the field it was derived from was declared; keeping the attribute made an
        optional field report itself as required to every consumer that reads attributes rather than the
        type, such as
        @ref DataProvider::DataProviderActionCatalog::getActionOptionFromFields() "getActionOptionFromFields()".
    */
    AbstractDataField getOrNothingType() {
        AbstractDataProviderType new_type = type.getOrNothingType();
        if (new_type == type && !attr.required) {
            return self;
        }
        QoreDataField rv = copy();
        rv.type = new_type;
        if (rv.attr.required) {
            remove rv.attr.required;
        }
        return rv;
    }

    #! Returns a mandatory (i.e. not "or nothing") field equivalent to the current field
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable mandatory field

        @return a mandatory (i.e. not "or nothing") field equivalent to the current field

        @since DataProvider 3.0
    */
    AbstractDataField getMandatoryType() {
        return getNewFieldType(type.getMandatoryType());
    }

    #! Returns a copy of this field published under a different name
    /** @param new_name the name for the returned field
        @param new_display_name the display name for the returned field; if not present, the display name is
        re-derived from \a new_name when the current display name was itself derived from the current name,
        and is otherwise preserved

        @return a copy of this field with the new name

        @since DataProvider 3.8
    */
    AbstractDataField getRenamedField(string new_name, *string new_display_name) {
        QoreDataField rv = copy();
        if (!new_display_name.val() && display_name == AbstractDataField::getDisplayName(name)) {
            # the display name was derived from the old name, so re-derive it from the new one; an explicitly
            # assigned display name is preserved instead, because it was a deliberate choice
            new_display_name = AbstractDataField::getDisplayName(new_name);
        }
        rv.name = new_name;
        if (new_display_name.val()) {
            rv.display_name = new_display_name;
        }
        return rv;
    }

    #! Makes a copy of the field that belongs to the code that makes it
    /** The copy is not a shared object (see AbstractDataField::copy(), which resets its shared state): what the class
        does for a field that is a shared object keeps no state of its own (updateFieldType() freezes the new type of
        a field that is a shared object, which the copy no longer is) (qore#7728, qore#7667)
    */
    copy() {
        # no own guarded state
    }

    #! Updates the field type
    /** @param type the final or replacement field type
        @return this field
        @throw any type conversion error when finalizing choices from an AutoType placeholder
        @throw SANDBOX-REGISTRATION-ERROR the field is a shared object, and the type reaches an object that is not
        frozen; the field is not changed (DataProvider 3.28, qore#8992)
        Explicit type replacements leave choice replacement to the caller, such as a wire codec overlay.
    */
    AbstractDataField updateFieldType(AbstractDataProviderType type) {
        checkChange();
        if (SandboxManager::isSharedObject(self) && SandboxManager::isRegisteredObject(self)) {
            DataProvider::freezePublishedObjects(type);
        }
        # Schema adapters initially build fields with AutoType to break recursive graphs.
        # Convert choices before publishing the final type, including integer/boolean
        # values represented as strings by schema lookup sets. Labels remain untouched.
        *list<hash<AllowedValueInfo>> converted;
        if (*Type value_type = self.type.getValueType()) {
            Type previous_type = value_type;
            if (previous_type.isEqual(AutoType)) {
                converted = allowed_values;
            }
        }
        foreach hash<AllowedValueInfo> choice in (converted) {
            choice.value = DataProviderAllowedValueKeys::acceptChoiceValue(type, choice.value);
            converted[$#] = choice;
        }
        # the type of a field that is a shared object or frozen is shared as well (qore#7728, qore#9085)
        if (SandboxManager::isSharedObject(self)) {
            # a type that sandboxed code created cannot be marked: it cannot be held by a shared field (qore#7740)
            Priv::freeze_for_shared(type);
            # every caller of a registry that published the field would share what the type holds; a type that never
            # passed such a check is walked, its members at every access level (qore#8992)
            SandboxManager::checkPublishedObjects(type);
        } else if (frozen) {
            type.freeze();
        }
        self.type = type;
        if (converted) {
            setAllowedValues(converted, allowed_values_creatable);
        }
        # the documented default of a schema is converted to the final type, or dropped if the type refuses it
        if (exists remote_default_value) {
            setRemoteDefaultValue(remote_default_value);
        }
        return self;
    }

    #! Returns any example value for the field, if present
    /** @param emap a hash to ensure that examples are only produced once
        @param fname any field context for the value

        @return any example value for the field, otherwise the default value for the field, otherwise the example
        value for the type

        @since DataProvider 3.0
    */
    auto getExampleValue(*hash<string, bool> emap, *string fname) {
        return example_value ?? default_value ?? AbstractDataField::getExampleValue(emap, display_name ?? name);
    }

    #! returns information about the field
    hash<DataFieldInfo> getConfigInfo() {
        return <DataFieldInfo>{
            "name": name,
            "display_name": display_name,
            "short_desc": short_desc,
            "desc": desc,
            "default_value": getDefaultValue(),
            "example_value": example_value,
            "remote_default_value": remote_default_value,
            "allowed_values": allowed_values,
            "allowed_values_creatable": allowed_values_creatable ?? False,
            "element_allowed_values": element_allowed_values,
            "element_allowed_values_creatable": element_allowed_values_creatable ?? False,
            "type": getType().getConfigInfo(),
            "attr": attr.hasKey(Priv::OptionalMember) ? Priv::get_described_attributes(attr) : attr,
        };
    }

    #! returns a field with the new type
    /** @return a field with the new type
    */
    private AbstractDataField getNewFieldType(AbstractDataProviderType new_type) {
        AbstractDataProviderType type = getType();
        if (new_type == type) {
            return self;
        }
        QoreDataField rv = copy();
        rv.type = new_type;
        return rv;
    }

    #! Checks for string values in a hash
    private static checkString(bool required, hash<auto> h, ...) {
        foreach string key in (argv) {
            if (h{key}.typeCode() != NT_STRING && (required || exists h{key})) {
                throw "QORE-DATA-FIELD-ERROR", sprintf("missing or invalid key %y; expecting type \"string\"; got %y "
                    "instead (value: %y)", key, h{key}.fullType(), h{key});
            }
        }
    }

    #! Checks for hash values in a hash
    private static checkHash(bool required, hash<auto> h, ...) {
        foreach string key in (argv) {
            if (h{key}.typeCode() != NT_HASH && (required || exists h{key})) {
                throw "QORE-DATA-FIELD-ERROR", sprintf("missing or invalid key %y; expecting type \"hash\"; got %y "
                    "instead (value: %y)", key, h{key}.fullType(), h{key});
            }
        }
    }
}
}
