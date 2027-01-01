# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore HashDataType class definition

/* HashDataType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
/** @note objects of this type are only compatible if their fields are compatible; non-matching fields of other types
    are automatically considered compatible; change the default "other field type" by calling
    setDefaultOtherFieldType() to change this; calling setDefaultOtherFieldType() with no argument removes
    compatibility with non-matching fields in other types.

    Additionally, adding any fields before calling setDefaultOtherFieldType() will also remove compatibility with
    unknown fields

    @anchor hashdatatype_optional_by_defaults
    A record type whose added fields all have default values is optional: it gives the record of the default values
    when no value is provided, and like any other optional type it has @ref nothing and @ref null among its accepted
    types, supports no type options, and its description restores an optional type.  A mandatory field without a default value keeps
    the record mandatory (see addField()).

    A type restored from the description of a @ref hashdecl "hashdecl" type accepts a value without a mandatory member,
    as the hashdecl type does.  This is not part of the type's serialized data: a type that is stored as a serialized
    object and read again requires the member; an application that needs it to last stores the description (getInfo()).
*/
public class HashDataType inherits QoreDataType {
    private {
        #! Fields
        hash<string, AbstractDataField> fields;

        #! Optional lazy field builder (returns a built HashDataType); see setLazyFields()
        transient *LazySharedValue lazy_fields;

        #! Optional runner calling lazy_fields.get() inside the schema's type-build lock
        transient *code lazy_fields_run;

        #! True while a schema builder is populating this type's fields and default_other_field_type (qore#9671)
        transient bool building_fields = False;

        #! Weak references to the copies derived while this type is still building, by their unique hashes; synced in
        #! finishBuildingFields() (qore#9671)
        /** Weak, as is building_source: with strong references, the garbage collector walks the type and all its copies
            with each change of one of them
        */
        transient *hash<auto> building_followers;

        #! Weak reference to the type being built that this copy follows, if any (qore#9671)
        transient *HashDataType building_source;

        #! allow other fields
        *AbstractDataProviderType default_other_field_type =
            Priv::get_data_type(AbstractDataProviderType::anyType);

        #! default other field type set mamnually?
        bool manual_default_other_field_type = False;

        #! if the type requires validation
        bool has_default_other_field_type = False;

        #! if the default value should be validated
        bool default_value_needs_check;

        #! Are any fields required?
        bool required_fields;

        #! Set if the type is optional because its fields all have default values; see setOptionalByDefaults()
        bool optional_by_defaults;

        #! Required field groups - at least one field in each group must have a value
        /** Each inner list represents a group of field names where at least one must be provided.
            For example, @code (("input_path", "data"),) @endcode means either "input_path" or "data"
            must have a value.
        */
        *list<list<string>> required_groups;

        #! The names of the mandatory fields that can be missing in a value, as members of a hashdecl can be
        /** Set only in a type that is restored from a description that says so; a field that is added or replaced later
            is required.  Transient, as other versions of the module read serialized types and refuse a member that they
            do not know: a type that is read from serialized data requires the fields
        */
        transient *hash<string, bool> optional_members;
    }

    #! creates the object and assigns the name as the type
    /** @param name the name of the type
        @param options the options of the type; options that the type does not support are ignored
        @param tags the tags of the type
        @param default_value the default value of the type
        @param attr the display name and descriptions of the type

        @throw TYPE-OPTION-ERROR an option that the type does not support has a field or the description of a field as
        its value: fields are given with the constructor that takes them, or with addQoreFields() (qore#10125)

        @since DataProvider 3.45 an unsupported option whose value is a field or a field description is an error
    */
    constructor(string name = "hash<auto>", *hash<auto> options, *hash<auto> tags,
            *hash<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(AutoHashType, options, tags, default_value, attr) {
        self.name = name;
        checkFieldOptions(options);
    }

    #! creates the object and assigns the name as the given name or the base type's name
    /** @param base_type the base type
        @param name the name of the type; if not set, the name of the base type
        @param options the options of the type; options that the type does not support are ignored
        @param tags the tags of the type
        @param default_value the default value of the type
        @param attr the display name and descriptions of the type

        @throw TYPE-OPTION-ERROR an option that the type does not support has a field or the description of a field as
        its value: fields are given with the constructor that takes them, or with addQoreFields() (qore#10125)

        @since DataProvider 3.45 an unsupported option whose value is a field or a field description is an error
    */
    constructor(Type base_type, *string name, *hash<auto> options, *hash<auto> tags, *hash<auto> default_value,
            *hash<NameDescInfo> attr)
            : QoreDataType(base_type, options, tags, default_value, attr) {
        self.name = name ?? base_type.getName();
        checkFieldOptions(options);
    }

    #! creates the object and assigns the name as the given name or the base type's name
    constructor(Type base_type, *string name, hash<string, AbstractDataField> fields, *hash<auto> options,
            *hash<auto> tags, *hash<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(base_type, options, tags, default_value, attr) {
        self.name = name ?? base_type.getName();
        self.fields = fields;
        if (base_type == AutoHashType) {
            scanFieldsForRequired();
        }
    }

    #! creates the object from the given record description and assigns the name as the type
    constructor(string name = "hash<auto>", hash<string, AbstractDataField> fields, *hash<auto> options,
            *hash<auto> tags, *hash<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(AutoHashType, options, tags, default_value, attr) {
        self.name = name;
        self.fields = fields;
        scanFieldsForRequired();
    }

    #! creates the object from the given TypedHash
    constructor(Qore::Reflection::TypedHash t, *hash<auto> options, *hash<auto> tags, *hash<auto> default_value,
            *hash<NameDescInfo> attr)
            : QoreDataType(AutoHashType, options, tags, default_value, attr) {
        name = t.getName();
        map addFieldIntern($1), Priv::get_hashdecl_members(t);
    }

    #! Refuses an unsupported option whose value is a field or the description of a field (qore#10125)
    /** A hash of field descriptions given in place of fields matches the constructor that takes options; its fields
        would be ignored as unknown options, and the type would have no fields.  Other unsupported options are
        ignored, as by setOptions().

        @throw TYPE-OPTION-ERROR an unsupported option has a field or a field description as its value
    */
    private:internal checkFieldOptions(*hash<auto> options) {
        if (!options) {
            return;
        }
        *hash<string, hash<DataProviderTypeOptionInfo>> supported = getSupportedOptions();
        foreach hash<auto> i in (options.pairIterator()) {
            if (supported{i.key}) {
                continue;
            }
            if (i.value instanceof AbstractDataField
                || (i.value.typeCode() == NT_HASH && i.value.hasKey("type"))) {
                throw "TYPE-OPTION-ERROR", sprintf("type %y: option %s is not supported, and its value is a field or "
                    "the description of a field; fields are given with the constructor that takes "
                    "hash<string, AbstractDataField>, or with addQoreFields()", getName(),
                    AbstractDataProvider::getErrorName(i.key));
            }
        }
    }

    #! Copy and set new fields in the copy
    HashDataType copyWithFields(hash<string, AbstractDataField> fields) {
        HashDataType rv = copy();
        remove rv.building_source;
        remove rv.lazy_fields;
        remove rv.lazy_fields_run;
        rv.fields = fields;
        remove rv.optional_members;
        return rv;
    }

    #! Attaches a lazy field builder that populates fields on first read
    setLazyFields(LazySharedValue builder, *code runner) {
        checkChange("fields");
        lazy_fields = builder;
        lazy_fields_run = runner;
    }

    #! Returns @ref True if this type builds its fields lazily
    bool hasLazyFields() {
        return exists lazy_fields;
    }

    #! Returns @ref True if this type has deferred fields that have not been built yet (qore#10474)
    bool hasUnbuiltLazyFields() {
        return exists lazy_fields && !lazy_fields.isBuilt();
    }

    #! Returns the runner that executes a lazy field builder inside its schema's type-build lock, if any
    *code getLazyFieldsRunner() {
        return lazy_fields_run;
    }

    #! Returns the built HashDataType holding this type's fields (self if not lazy)
    private HashDataType getFieldSource() {
        if (!lazy_fields) {
            return self;
        }
        return lazy_fields.isBuilt()
            ? lazy_fields.get()
            : (lazy_fields_run ? lazy_fields_run(lazy_fields) : lazy_fields.get());
    }

    #! Materializes lazy fields onto this mutable type before a mutating operation
    private materializeLazyFields() {
        if (!lazy_fields) {
            return;
        }
        HashDataType src = getFieldSource();
        fields = src.fields ?? {};
        default_other_field_type = src.default_other_field_type;
        has_default_other_field_type = boolean(src.has_default_other_field_type);
        manual_default_other_field_type = boolean(src.manual_default_other_field_type);
        optional_members = src.optional_members;
        default_value = src.default_value;
        default_value_needs_check = boolean(src.default_value_needs_check);
        required_fields = boolean(src.required_fields);
        if (src.optional_by_defaults && !or_nothing_type) {
            setOptionalByDefaults(True);
        }
        remove lazy_fields;
        remove lazy_fields_run;
    }

    #! Includes materialized lazy fields when serializing this type
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        HashDataType src = lazy_fields ? getFieldSource() : self;
        return {
            "fields": src.fields ?? {},
            "default_other_field_type": src.default_other_field_type,
            "has_default_other_field_type": boolean(src.has_default_other_field_type),
            "manual_default_other_field_type": boolean(src.manual_default_other_field_type),
            "optional_by_defaults": boolean(src.optional_by_defaults),
            "default_value_needs_check": boolean(src.default_value_needs_check),
            "required_fields": boolean(src.required_fields),
            "required_groups": required_groups,
        };
    }

    #! Marks this type as actively having its fields populated by a schema builder (qore#9671)
    /** Any copy derived via @ref copy(), @ref getOrNothingType(), @ref getMandatoryType(), or
        @ref copyWithConstraints() while building is active is registered as a follower and updated with the complete
        fields and @c default_other_field_type when @ref finishBuildingFields() runs, making truncated recursive copies
        impossible.

        @see finishBuildingFields()
        @since DataProvider 3.33
    */
    beginBuildingFields() {
        checkChange("fields");
        building_fields = True;
    }

    #! Returns @ref True if the fields of this type, or of the type that it follows, are still being added (qore#9671)
    /** @since DataProvider 3.33
    */
    bool isBuildingFields() {
        # a type that was destroyed before its build ended gives no object
        return building_fields || (building_source ? True : False);
    }

    #! Registers a type that gets the fields of this type when @ref finishBuildingFields() is called (qore#9671)
    /** @param follower a copy or derived HashDataType constructed while this type is still being built

        @since DataProvider 3.33
    */
    registerBuildingFollower(HashDataType follower) {
        HashDataType root = building_source ?? self;
        if (!root.building_fields || follower === root) {
            return;
        }
        # the follower gets the fields of another type: refused where a setter is refused
        follower.checkChange("fields");
        follower.building_source := root;
        root.building_followers{get_object_unique_hash(follower)} := follower;
    }

    #! Completes field building on this type and syncs all derived copies registered while building (qore#9671)
    /** Always call from an @c on_exit block paired with @ref beginBuildingFields() so transient follower references
        are cleared before the type is frozen or returned even when an exception interrupts the build.

        @param commit if @ref True, sync the completed fields and @c default_other_field_type onto every still-attached
        follower; if @ref False (aborted build), only clear transient build state

        @return the followers that only the type build that created them can change (see
        @ref AbstractDataProviderType::runImmutableTypeBuild(); since DataProvider 3.73), if any: they have the fields,
        and the code of the build that calls this method calls @ref syncBuiltDataTo() for each of them, as a call that
        this method made would not be recognized as a call of that code; an exception in such a call is raised to the
        code that asked for the type, the build of which failed: it leaves the followers after it without that data,
        and neither they nor this type are kept for a later caller

        @since DataProvider 3.33
    */
    *list<HashDataType> finishBuildingFields(bool commit = True) {
        if (!building_fields) {
            return NOTHING;
        }
        checkChange("fields");
        building_fields = False;
        *hash<auto> followers = remove building_followers;
        list<HashDataType> rv = ();
        foreach string key in (keys followers) {
            # a copy that has been destroyed gives no object
            *HashDataType follower = followers{key};
            if (!follower || follower.building_source !== self) {
                continue;
            }
            remove follower.building_source;
            if (!commit) {
                continue;
            }
            if (follower.isChangedByBuildOnly()) {
                copyBuiltFieldsTo(follower);
                push rv, follower;
            } else {
                syncBuiltFieldsTo(follower);
            }
        }
        return rv ? rv : NOTHING;
    }

    #! Copies the data that a subclass adds to the fields onto a type that got the fields of this one
    /** For the followers that @ref finishBuildingFields() returns.  The method of this class does nothing.  Only the
        modules that build types from schemas (see @ref runImmutableTypeBuild()) can override it with an effect: the
        override checks the change of \a target with @ref checkChange() itself, which refuses every other module

        @param target the type that got the fields

        @since DataProvider 3.73
    */
    syncBuiltDataTo(HashDataType target) {
    }

    #! Copies the completed fields and field-dependent flags from this builder onto \a target (qore#9671)
    /** Subclasses that carry additional build-time field metadata (such as read-only response fields) override this
        method and call @c HashDataType::syncBuiltFieldsTo(target).  It is not called for a type that only the type
        build that created it can change: see @ref syncBuiltDataTo()
    */
    private syncBuiltFieldsTo(HashDataType target) {
        copyBuiltFieldsTo(target);
    }

    #! Copies the fields and the flags that depend on them onto \a target
    private:internal copyBuiltFieldsTo(HashDataType target) {
        # what the target gets is checked as in a setter, before the target is changed
        target.checkChange("fields");
        list<object> held = cast<list<object>>(fields ? fields.values() : ());
        if (default_other_field_type) {
            push held, default_other_field_type;
        }
        if (held) {
            target.freezeHeldList(held);
        }
        # a type without fields has no value here
        target.fields = fields ?? {};
        target.required_fields = boolean(required_fields);
        target.default_value = default_value;
        target.default_value_needs_check = boolean(default_value_needs_check);
        target.required_groups = required_groups;
        target.optional_members = optional_members;
        if (!target.or_nothing_type && optional_by_defaults) {
            target.setOptionalByDefaults(True);
        } else if (target.or_nothing_type) {
            target.optional_by_defaults = boolean(optional_by_defaults);
        }
        target.default_other_field_type = default_other_field_type;
        target.manual_default_other_field_type = manual_default_other_field_type;
        target.has_default_other_field_type = has_default_other_field_type;
        if (tags.dynamic && !target.tags.dynamic) {
            target.setDynamicTag();
        }
    }

    #! Makes a copy of the type that belongs to the code that makes it
    /** The copy is not a shared object (see AbstractDataProviderType::copy(), which resets its shared and frozen
        state): what the class does for a type that is a shared object keeps no state of its own.  getDefaultValue()
        records the check of the default value in an update scope for such a type, and the result is the same for the
        copy, which has the same fields and default value, and which records the next result as an ordinary type; the
        types and fields that it holds are those of the original, and those added to it are frozen only if it is
        frozen (qore#7728, qore#7667)
    */
    copy(HashDataType old) {
        # Clear build-tracking state on the copy; if the original is still being built (or follows a builder still in
        # progress), register this copy so finishBuildingFields() syncs the complete fields and default_other_field_type
        # onto it before the build completes (qore#9671)
        building_fields = False;
        remove building_followers;
        remove building_source;
        if (old.building_fields || old.building_source) {
            (old.building_source ?? old).registerBuildingFollower(self);
        }
    }

    #! Sets the default field type for unlisted fields
    setDefaultOtherFieldType(*AbstractDataProviderType default_other_field_type) {
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        # a type that a frozen type holds is shared as well (qore#7728); one that cannot be is refused before it is
        # set (qore#7740)
        if (default_other_field_type && (frozen || SandboxManager::isSharedObject(self))) {
            freezeHeld(default_other_field_type);
        }
        remove building_source;
        self.default_other_field_type = default_other_field_type;
        if (default_other_field_type) {
            has_default_other_field_type = default_other_field_type.hasType();
            if (default_other_field_type.getTags().dynamic) {
                setDynamicTag();
            }
        } else {
            has_default_other_field_type = False;
        }
        manual_default_other_field_type = True;
    }

    #! Returns True if the type has a default field type for undeclared fields
    bool hasDefaultOtherFieldType() {
        return lazy_fields ? getFieldSource().has_default_other_field_type : has_default_other_field_type;
    }

    #! Returns the default field type for undeclared fields, if any
    *AbstractDataProviderType getDefaultOtherFieldType() {
        return lazy_fields ? getFieldSource().default_other_field_type : default_other_field_type;
    }

    #! Sets required field groups where at least one field in each group must have a value
    /** @param groups list of field name groups; at least one field in each group must be provided

        @return self for chaining

        @par Example:
        @code{.py}
# Require either input_path or data to be provided
type.setRequiredGroups((("input_path", "data"),));

# Multiple groups: require (input_path OR data) AND (output_path OR return_data)
type.setRequiredGroups((("input_path", "data"), ("output_path", "return_data")));
        @endcode

        @throw REQUIRED-GROUP-ERROR if a field name in a group does not exist in the type

        @since DataProvider 3.1
    */
    HashDataType setRequiredGroups(list<list<string>> groups) {
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        # Validate all field names exist
        foreach list<string> group in (groups) {
            if (group.empty()) {
                throw "REQUIRED-GROUP-ERROR", sprintf("empty required group in type %y", getName());
            }
            foreach string field_name in (group) {
                if (!fields{field_name}) {
                    throw "REQUIRED-GROUP-ERROR", sprintf("field %y in required group does not exist in type %y; "
                        "known fields: %y", field_name, getName(), keys fields);
                }
            }
        }
        required_groups = groups;
        return self;
    }

    #! Returns the required field groups, if any
    /** @return the list of required field groups, or @ref nothing if none are set

        @since DataProvider 3.1
    */
    *list<list<string>> getRequiredGroups() {
        return required_groups;
    }

    #! Returns True if the type has required field groups
    /** @return True if required field groups are defined

        @since DataProvider 3.1
    */
    bool hasRequiredGroups() {
        return required_groups.val();
    }

    #! Convert to an "or-nothing" type if all fields are optional
    checkConvertOrNothing() {
        if (type.isOrNothingType()) {
            return;
        }
        # a type without fields has no value here
        *hash<string, AbstractDataField> f = lazy_fields ? getFieldSource().fields : fields;
        foreach AbstractDataField field in (f.iterator()) {
            if (!field.getType().isOrNothingType() && !exists field.getDefaultValue()) {
                return;
            }
        }
        # the type is changed only here, so a call that changes nothing is not refused
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        # convert to *hash<auto>
        type = type.getOrNothingType();
    }

    #//! Returns the default value for the type or @ref nothing if the type has no default value
    /** @par Example:
        @code{.py}
auto v = t.getDefaultValue();
        @endcode

        @return the default value for the type or @ref nothing if the type has no default value

        @throw STACK-LIMIT-EXCEEDED the stack was exhausted while the default value was checked
        @throw THREAD-CANCELLED the thread was cancelled while the default value was checked
        @throw PROGRAM-INTERRUPTED the Program was interrupted while the default value was checked
        @throw SANDBOX-TIMEOUT a time limit of a sandbox was reached while the default value was checked
        @throw SANDBOX-MEMORY-LIMIT the memory limit of a sandbox was reached while the default value was checked
        @throw SCHEMA-CHECK-LIMIT-ERROR the default value was read in the check of another value, which reached its
        limit; see @ref dataprovider_check_limit

        @note The default value is checked against the type when it is first read, and the result is kept for every
        caller of the type: a default value that the type refuses, or whose own check reaches the limit, is removed.  A
        check that fails in the context of its caller (see the exceptions above) is not kept, and neither is a failed
        check by a caller that a sandbox governs, which gets no default value from that call, as its sandbox can deny
        something to the code of the type (qore#7734).  A type whose deferred fields have not been read yet returns
        @ref nothing without building them.
    */
    *hash<auto> getDefaultValue() {
        if (lazy_fields) {
            if (!lazy_fields.isBuilt()) {
                return;
            }
            return getFieldSource().getDefaultValue();
        }
        if (default_value && default_value_needs_check) {
            bool ok;
            try {
                acceptsValue(default_value);
                ok = True;
            } catch (hash<ExceptionInfo> ex) {
                # the result of the check is recorded for every caller of the type, so an error that the caller's
                # context can cause fails the caller's call only and is not recorded (qore#7734)
                if (HashDataType::isContextError(ex.err)) {
                    rethrow;
                }
                # the check of a sandboxed caller can also fail because the sandbox denies something to the code of
                # a type, with any error (the check of a field reports it as a refusal): such a caller, and one whose
                # sandbox cannot be resolved, does not get the default value, but does not remove it for the other
                # callers either
                if (!SandboxManager::createsSharedObjects() || !SandboxManager::isProcessWideRegistrationAllowed()) {
                    return;
                }
            }
            # a type that is a shared object records the result of the check in an update scope, as its reader can
            # be sandboxed (qore#7728)
            code record = sub () {
                if (ok) {
                    remove default_value_needs_check;
                } else {
                    remove default_value;
                }
            };
            bool kept = True;
            if (SandboxManager::isSharedObject(self)) {
                SandboxManager::updateSharedObject(self, record);
            } else {
                # the result is not kept if the checks of a registered object refuse the write (qore#8934)
                kept = Priv::write_unshared_cache(self, record);
            }
            if (!ok) {
                # a failed check whose write is refused cannot happen: only code that a sandbox governs has its
                # write refused, and its failed check returns above; the default value that the type refuses is
                # never returned
                if (!kept) {
                    throw "INTERNAL-ERROR", sprintf("%s::getDefaultValue(): a failed check of the default value "
                        "could not be kept (qore#8934)", self.className());
                }
                return;
            }
        }
        return default_value;
    }

    #! Returns True if the error raised by the check of the default value means that the check failed in the context
    #! of its caller, whatever the value: the work of the thread was ended, or the limit of the check of another
    #! value that is in progress in this thread; see getDefaultValue()
    private:internal static bool isContextError(string err) {
        if (AbstractDataProviderType::isCheckEnded(err)) {
            return True;
        }
        # the check of the default value is counted in the check in progress, if any, with whatever error it ends
        *Priv::ValueCheckBudget budget = Priv::ValueCheckBudget::getCurrent();
        return budget && budget.isUsedUp();
    }

    #! Checks the fields that are not declared; see Priv::ValueCheckBudget::begin()
    private:internal hash<auto> acceptsOutermostOtherFields(hash<auto> others) {
        on_exit {
            # inline, as a call can fail at the stack limit, which can also have left the counts of the unions too high
            remove Priv::checked_value;
            remove Priv::check_budget;
            Priv::alternatives = Priv::nested = Priv::checks = 0;
            remove Priv::part_limits;
        }
        Priv::ValueCheckBudget::begin(others);
        hash<auto> rv;
        try {
            rv = acceptsOtherFields(others, False);
        } catch (hash<ExceptionInfo> ex) {
            Priv::ValueCheckBudget::finishCurrent();
            rethrow;
        }
        Priv::ValueCheckBudget::finishCurrent();
        return rv;
    }

    #! Checks the fields that are not declared with the type for them
    /** @param others the fields
        @param counting if the checks are counted

        @return the fields with the accepted values
    */
    private:internal hash<auto> acceptsOtherFields(hash<auto> others, bool counting) {
        hash<auto> rv = {};
        foreach hash<auto> i in (others.pairIterator()) {
            if (counting && ++Priv::checks > Priv::next_stop) {
                Priv::check_budget.stop();
            }
            try {
                *AbstractDataProviderType other_type = getDefaultOtherFieldType();
                rv{i.key} = other_type.acceptsValue(i.value);
            } catch (hash<ExceptionInfo> ex) {
                rethrow AbstractDataProviderType::getRefusalErrorCode(ex.err, exists i.value),
                    sprintf("Error in type %y default field %y: %s: %s", getName(), i.key, ex.err, ex.desc);
            }
        }
        return rv;
    }

    #! Returns the value if the value can be assigned to the type
    /** @param input_value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type
        @throw MISSING-VALUE-ERROR a required field is absent and has no default
    */
    auto acceptsValue(auto input_value) {
        HashDataType src = lazy_fields ? getFieldSource() : self;
        # specific check to provide a better error message in case of a missing argument
        on_error if (!exists input_value && src.fields && $1.err == "TYPE-VALUE-ERROR") {
            rethrow "MISSING-VALUE-ERROR", sprintf("No input value provided for hash type %y with defined fields: "
                "%y: %s", getName(), keys src.fields, $1.desc);
        }
        auto value;
        bool checked;
        if (exists input_value) {
            if (input_value.typeCode() != NT_HASH) {
                value = {} + QoreDataType::acceptsValue(input_value);
                checked = True;
            } else {
                value = {} + input_value;
            }
        } else if (or_nothing_type && !src.optional_by_defaults) {
            # a missing optional record is nothing; a record made optional by its fields' default values (see
            # setOptionalByDefaults()) is the record of the default values
            return;
        }
        *hash<auto> value_copy = value;
        # the fields are counted when they are checked, if this is the check of an alternative of a union: an
        # alternative that refuses the value at its first field does not check the others
        bool counting = False;
        if (Priv::alternatives && Priv::check_budget) {
            counting = True;
            if ((Priv::checks += (elements value) / Priv::PartsPerCheck) > Priv::next_stop) {
                Priv::check_budget.stop();
            }
        }
        # check fields if any are defined
        foreach AbstractDataField field in (src.fields.iterator()) {
            string key = field.getName();
            auto val = remove value_copy{key};
            if (!exists val) {
                if (exists (auto dv = field.getDefaultValue())) {
                    value{key} = dv;
                    continue;
                }
                if (!field.isMandatory() && !field.getAttributes().required) {
                    continue;
                }
                if (!value.hasKey(key)) {
                    # only a hash can be without the member
                    if (input_value.typeCode() == NT_HASH && src.optional_members{key}
                        && !field.getAttributes().required) {
                        continue;
                    }
                    throw "MISSING-VALUE-ERROR", sprintf("Error in type %y: required field %y is absent",
                        getName(), key);
                }
            }
            if (counting && ++Priv::checks > Priv::next_stop) {
                Priv::check_budget.stop();
            }
            try {
                value{key} = field.acceptsValue(val);
            } catch (hash<ExceptionInfo> ex) {
                AbstractDataProviderType field_type = field.getType();
                # a failed check keeps its code also for a missing value; see getRefusalErrorCode()
                rethrow AbstractDataProviderType::getRefusalErrorCode(ex.err, exists val),
                    sprintf("Error in type %y %s %s "
                    "field %y: %s: %s", getName(), field.isMandatory() ? "mandatory" : "optional",
                    field_type.getBaseTypeName(), key, ex.err, ex.desc);
            }
        }
        if (value_copy) {
            if (src.default_other_field_type) {
                if (src.has_default_other_field_type) {
                    # the number of these fields depends on the value, so they have one budget
                    value += Priv::checked_value
                        ? acceptsOtherFields(value_copy, counting)
                        : acceptsOutermostOtherFields(value_copy);
                } else {
                    value += value_copy;
                }
            } else if (src.fields) {
                throw "TYPE-VALUE-ERROR", sprintf("Error in type %y: unsupported fields in value: %s; known "
                    "fields: %y", getName(), AbstractDataProvider::getErrorNames(keys value_copy), keys src.fields);
            }
        }
        # Validate required field groups
        if (required_groups) {
            foreach list<string> group in (required_groups) {
                bool has_value = False;
                foreach string field_name in (group) {
                    if (exists value{field_name} && value{field_name}.val()) {
                        has_value = True;
                        break;
                    }
                }
                if (!has_value) {
                    throw "REQUIRED-FIELD-GROUP-ERROR", sprintf("Error in type %y: at least one of the following "
                        "fields must have a value: %y", getName(), group);
                }
            }
        }
        checkConstraints(value);
        return value;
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
        # a recursive type compares a pair of types again while the pair is being compared; the pair is assignable as
        # far as the comparison in progress goes, so that the comparison of two recursive types terminates
        Priv::accept_type_pair(pair);
        HashDataType src = lazy_fields ? getFieldSource() : self;
        *hash<string, AbstractDataField> other_fields = t.getFields();
        if (src.fields && other_fields) {
            foreach AbstractDataField field in (src.fields.iterator()) {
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
                if (!src.default_other_field_type) {
                    return False;
                }
                if (src.has_default_other_field_type) {
                    return accepted = True;
                }
                foreach AbstractDataField other_field in (other_fields.iterator()) {
                    if (!src.default_other_field_type.isAssignableFrom(other_field.getType())) {
                        return False;
                    }
                }
            }
        }
        return accepted = QoreDataType::isAssignableFrom(t);
    }

    #! Adds a set of fields from a hash
    /** @param new_fields a hash keyed by field name where values are hashes that can be processed by
        @ref QoreDataField::constructor(hash\\<auto\\>) "QoreDataField::constructor(hash<auto>)"

        @since DataProvider 3.0
    */
    HashDataType addQoreFields(hash<auto> new_fields) {
        if (lazy_fields) {
            checkChange("fields");
            materializeLazyFields();
        }
        checkChange("fields");
        if (!new_fields) {
            return self;
        }
        # the fields are made, and for a frozen type shared and checked (qore#7728), before the type is changed, so
        # that a refusal leaves it as it was (qore#8992)
        hash<string, QoreDataField> new_field_map = {};
        hash<string, bool> new_field_names = {};
        foreach hash<auto> i in (new_fields.pairIterator()) {
            if (fields{i.key}) {
                throw "ADD-QORE-FIELDS-ERROR", sprintf("field %y already exists in hash %y", i.key, name);
            }
            if (i.value.typeCode() != NT_HASH) {
                throw "ADD-QORE-FIELDS-ERROR", sprintf("field %y to be added has a value of type %y; expecting "
                    "\"hash\"", i.key, i.value.fullType());
            }
            # the description can be a typed hash, such as a hash of types only, which cannot take the name
            hash<auto> field_desc = {};
            field_desc += i.value;
            if (!exists field_desc.name) {
                field_desc.name = i.key;
            }
            on_error rethrow $1.err, sprintf("%s (while adding field %y to type %y from hash: %y)", $1.desc, i.key,
                name, field_desc);
            QoreDataField field(field_desc);
            # the fields are added only once all are made: a field whose name is that of a field of the type, or of
            # another field of the call, is refused before the type is changed
            string field_name = field.getName();
            if (fields{field_name} || new_field_names{field_name}) {
                throw "ADD-QORE-FIELDS-ERROR", sprintf("field %y already exists in hash %y", field_name, name);
            }
            new_field_names{field_name} = True;
            if (frozen || SandboxManager::isSharedObject(self)) {
                freezeHeld(field);
            }
            new_field_map{i.key} = field;
        }
        foreach hash<auto> i in (new_field_map.pairIterator()) {
            QoreDataField field = i.value;
            on_error rethrow $1.err, sprintf("%s (while adding field %y to type %y from hash)", $1.desc, i.key,
                name);
            addFieldIntern(field);

            if (exists (auto fv = field.getDefaultValue())) {
                default_value{i.key} = fv;
                if (!default_value_needs_check) {
                    default_value_needs_check = True;
                }
            }
            if (field.getType().getTags().dynamic) {
                setDynamicTag();
            }
        }
        return self;
    }

    #! Returns the fields of the type and the default type of its undeclared fields; see AbstractDataProviderType::getHeld()
    private *list<object> getHeld() {
        if (lazy_fields) {
            return lazy_fields.isBuilt() ? getFieldSource().getHeld() : (lazy_fields,);
        }
        list<object> rv = fields ? (map $1, fields.iterator()) : ();
        if (default_other_field_type) {
            push rv, default_other_field_type;
        }
        return rv;
    }

    #! Marks the fields of the type and their types as shared; see AbstractDataProviderType::freeze()
    private freezeImpl() {
        if (lazy_fields) {
            if (lazy_fields.isBuilt()) {
                getFieldSource().freeze();
            }
            return;
        }
        map $1.freeze(), fields.iterator();
        if (default_other_field_type) {
            default_other_field_type.freeze();
        }
    }

    #! Adds a field to the type
    /** @param field field to add
        @return this type
        @note A mandatory field without a default keeps an automatically constructed hash mandatory,
        regardless of whether other fields with defaults are added before or after it. Explicitly optional
        hash types remain optional while retaining their fields' requirements when a hash is supplied.

        @par Example
        @code{.py}
HashDataType invoice("Invoice");
invoice.addField(new QoreDataField("currency", "Invoice currency", StringType));
invoice.addField(new QoreDataField("approved", "Approval status", BoolOrNothingType, False));
# The invoice and currency field remain mandatory; approved defaults to False.
        @endcode
    */
    HashDataType addField(AbstractDataField field) {
        # refuses a change of a shared type and one of a type of another tenant (qore#8966)
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        # a field added to a frozen or shared type is shared as well (qore#7728)
        if (frozen || shared_object || SandboxManager::isSharedObject(self)) {
            freezeHeld(field);
        }
        # a type that is changed on its own no longer follows the type that it was copied from (qore#9671)
        remove building_source;
        postProcessAddedField(fields{field.getName()} = field);
        return self;
    }

    #! Sets the fields of the type, replacing any fields it has, as the constructor with fields does
    /** A type restored from its description is created before its fields, so that a field that refers back to it,
        directly or through other types, can be the type itself; see
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()"

        @param fields the fields of the type

        @return the type itself

        @par Example:
        @code{.py}
HashDataType node("node", {});
# a field whose type is the type itself
hash<string, AbstractDataField> fields = {
    "parent": new QoreDataField("parent", "the parent node", node.getOrNothingType()),
};
node.setFields(fields);
        @endcode

        @since DataProvider 3.11
    */
    HashDataType setFields(hash<string, AbstractDataField> fields) {
        checkChange("fields");
        # the fields of a frozen or shared type are shared as well (qore#7728)
        if (frozen || SandboxManager::isSharedObject(self)) {
            list<AbstractDataField> incoming = fields.values();
            checkHeldList(incoming);
            bool has_required = type == AutoHashType && !required_fields && hasRequiredField(fields);
            freezeHeldList(incoming);
            self.fields = fields;
            if (has_required) {
                required_fields = True;
            }
        } else {
            self.fields = fields;
            if (type == AutoHashType && !required_fields && hasRequiredField(fields)) {
                required_fields = True;
            }
        }
        remove optional_members;
        remove building_source;
        remove lazy_fields;
        remove lazy_fields_run;
        return self;
    }

    #! Sets the names of the mandatory fields that can be missing in a value from the descriptions of the fields
    /** Called after the fields are set.  The descriptions are read and not the fields, as the types that the fields
        refer to can still be incomplete

        @param info the descriptions of the fields; see @ref DataProvider::DataFieldInfo::attr "DataFieldInfo::attr"
    */
    private setOptionalMembers(*hash<string, hash<DataFieldInfo>> info) {
        foreach hash<auto> i in (info.pairIterator()) {
            if (i.value.attr{Priv::OptionalMember} === True && i.value.type.mandatory
                && !exists i.value.default_value) {
                optional_members{i.key} = True;
            }
        }
    }

    #! Sets the fields of the type, as if they had been added in order to the type without fields
    /** Unlike setFields(), which keeps what the fields it replaces gave the type, the type's default value and
        whether it is optional because all its fields have default values are what the given fields give: a field
        the type had and is not given contributes nothing.  A type built from a schema for one direction of a
        value, such as the response type of a request type, is given its fields this way.

        @param fields the fields of the type, in order

        @return the type itself

        @par Example:
        @code{.py}
HashDataType response = request_type.copy();
# the response has no field for the write-only password, and has the read-only id
response.setFieldList((id_field, name_field));
        @endcode

        @since DataProvider 3.11
    */
    HashDataType setFieldList(list<AbstractDataField> fields) {
        checkChange("fields");
        if (SandboxManager::isSharedObject(self) && SandboxManager::isRegisteredObject(self)) {
            checkHeldList(fields);
            HashDataType prepared = copy();
            prepared.applyFieldList(fields);
            if (!SandboxManager::isSandboxed()) {
                DataProvider::freezePublishedObjects((prepared.fields, prepared.default_value));
                # what the publication does not freeze must be frozen already (qore#8992); see freezeHeldList()
                map Priv::freeze_for_shared($1), prepared.fields.iterator();
                SandboxManager::checkPublishedObjects((prepared.fields, prepared.default_value));
            }
            self.fields = prepared.fields;
            remove optional_members;
            default_value = prepared.default_value;
            default_value_needs_check = prepared.default_value_needs_check;
            required_fields = prepared.required_fields;
            default_other_field_type = prepared.default_other_field_type;
            if (optional_by_defaults != prepared.optional_by_defaults) {
                setOptionalByDefaults(prepared.optional_by_defaults);
            }
            if (prepared.tags.dynamic) {
                tags.dynamic = True;
            }
        } else {
            # the fields of a frozen type are shared as well (qore#7728), and are checked before the type is changed,
            # so that a refusal leaves it as it was (qore#8992)
            if (frozen) {
                freezeHeldList(fields);
            }
            applyFieldList(fields);
        }
        remove building_source;
        remove lazy_fields;
        remove lazy_fields_run;
        return self;
    }

    private:internal applyFieldList(list<AbstractDataField> fields) {
        self.fields = {};
        remove optional_members;
        remove default_value;
        default_value_needs_check = False;
        required_fields = False;
        if (optional_by_defaults) {
            setOptionalByDefaults(False);
        }
        map addFieldIntern($1), fields;
    }

    #! Adds a field to the type from a typed hash member
    HashDataType addField(Qore::Reflection::TypedHashMember mem) {
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        addFieldIntern(mem);
        return self;
    }

    #! Replaces an existing field with a new definition
    /** @throw REPLACE-FIELD-ERROR the field to replace does not exist
    */
    HashDataType replaceField(AbstractDataField field) {
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        if (!fields{field.getName()}) {
            throw "REPLACE-FIELD-ERROR", sprintf("Field %y cannot be replaced, as it does not exist",
                field.getName());
        }
        addFieldIntern(field);
        return self;
    }

    #! Adds or replaces a field with a new definition
    HashDataType addOrReplaceField(AbstractDataField field) {
        # refuses a change of a shared type and one of a type of another tenant (qore#8966)
        checkChange("fields");
        if (lazy_fields) {
            materializeLazyFields();
        }
        # a field added to a frozen or shared type is shared as well (qore#7728)
        if (frozen || shared_object || SandboxManager::isSharedObject(self)) {
            freezeHeld(field);
        }
        # a type that is changed on its own no longer follows the type that it was copied from (qore#9671)
        remove building_source;
        postProcessAddedField(fields{field.getName()} = field);
        return self;
    }

    #! Returns information on fields supported
    /** @return the descriptions of the fields; a mandatory field that can be missing in a value has the attribute
        \c qore_optional_member; see @ref DataProvider::DataFieldInfo::attr "DataFieldInfo::attr"
    */
    *hash<string, hash<DataFieldInfo>> getFieldInfo() {
        HashDataType src = lazy_fields ? getFieldSource() : self;
        *hash<string, hash<DataFieldInfo>> rv = QoreDataType::getFieldInfo();
        foreach string name in (keys src.optional_members) {
            rv{name}.attr = Priv::get_optional_member_attributes(rv{name}.attr);
        }
        return rv;
    }

    #! Returns the given field, if present, or @ref nothing if not
    *AbstractDataField getField(string name) {
        return (lazy_fields ? getFieldSource().fields : fields){name};
    }

    #! Returns the fields of the data structure; if any
    *hash<string, AbstractDataField> getFields() {
        return lazy_fields ? getFieldSource().fields : fields;
    }

    #! Returns a "soft" type equivalent to the current type
    /** @return a "soft" type equivalent to the current type
    */
    AbstractDataProviderType getSoftType() {
        if (soft_type) {
            return self;
        }
        # hold a conversion scope for the whole graph below this type, so that every type shared by more than one
        # field is converted once; the memo is released when the outermost conversion returns or fails
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        HashDataType rv(type, name, options, tags, default_value);
        keepNullOption(rv);
        rv.optional_by_defaults = boolean(optional_by_defaults);
        rv.setTypeConstraints(constraints);
        # publish the new type before converting fields: a field reaching this type again (a recursive type, or any
        # other path to it in the graph) then uses this object instead of converting this type a second time
        AbstractDataProviderType::publishSoftType(self, rv);
        if (manual_default_other_field_type && default_other_field_type) {
            rv.setDefaultOtherFieldType(AbstractDataProviderType::getSoftTypeShared(default_other_field_type));
        }
        map rv.addField($1.getSoftType()), getFields().iterator();
        if (required_groups) {
            rv.setRequiredGroups(required_groups);
        }
        rv.soft_type = True;
        return rv;
    }

    #! returns a description of the type as a hash
    hash<DataTypeInfo> getInfo(*bool simple) {
        # the base method describes the type of other fields as well (see getDefaultFieldTypeForInfo()), counts the
        # description and keeps it, so there is nothing to count or to keep here
        hash<DataTypeInfo> rv = QoreDataType::getInfo(simple);
        # a reference in a type graph description describes nothing else
        if (rv.type_ref) {
            return rv;
        }
        if (required_groups) {
            rv.required_groups = required_groups;
        }
        return rv;
    }

    #! Returns default_other_field_type for AbstractDataProviderType::getInfo() while this type is in rimap
    private *AbstractDataProviderType getDefaultFieldTypeForInfo() {
        HashDataType src = lazy_fields ? getFieldSource() : self;
        return !src.fields ? src.default_other_field_type : NOTHING;
    }

    #! Returns the description of the type that a field's configuration carries
    /** In addition to the members that AbstractDataProviderType::getConfigInfo() returns, a hash type that declares
        no fields describes the type of its other fields in \c default_field_type_info, as getInfo() does.

        @return the type's configuration description, including its default field type when applicable
        @par Example
        A configuration form can describe a hash-valued order field with
        <tt>order_field.getType().getConfigInfo()</tt> without expanding its declared fields.

        @since DataProvider 3.11
    */
    hash<DataTypeInfo> getConfigInfo() {
        bool first_part = Priv::open_type_parts(self);
        on_exit if (first_part) {
            remove Priv::iroot;
            remove Priv::imap;
            remove Priv::itrunc;
            remove Priv::union_results;
        }
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        hash<DataTypeInfo> rv = QoreDataType::getConfigInfo();
        HashDataType src = lazy_fields ? getFieldSource() : self;
        if (!src.fields && src.default_other_field_type) {
            string uh = Priv::get_described_identity(self);
            bool added = !exists rimap{uh};
            if (added) {
                rimap{uh} = get_object_unique_hash(self);
            }
            on_exit if (added) {
                remove rimap{uh};
            }
            rv.default_field_type_info = src.default_other_field_type.getInfo();
        }
        return rv;
    }

    #! Returns an "or nothing" type equivalent to the current type
    /** A record type made optional by the default values of its fields (see setOptionalByDefaults()) is already
        optional; as for any other type, the type returned is named as an "or nothing" type

        @return an "or nothing" type equivalent to the current type
    */
    AbstractDataProviderType getOrNothingType() {
        if (lazy_fields || !optional_by_defaults) {
            return QoreDataType::getOrNothingType();
        }
        HashDataType rv = copy();
        if (rv.name && rv.name !~ /^\*/) {
            rv.name = "*" + rv.name;
        }
        if (rv.display_name && rv.display_name !~ /^\*/) {
            rv.display_name = "*" + rv.display_name;
        }
        return rv;
    }

    #! Returns a mandatory (i.e. not "or nothing") type equivalent to the current type
    /** A record type made optional by the default values of its fields (see setOptionalByDefaults()) accepts a
        missing value as the record of the default values, so it has no mandatory equivalent and is returned itself

        @return a mandatory type equivalent to the current type, or the type itself if its fields' defaults make it
        optional
    */
    AbstractDataProviderType getMandatoryType() {
        return (!lazy_fields && optional_by_defaults) ? self : QoreDataType::getMandatoryType();
    }

    #! Returns an "or nothing" type equivalent to the current type as well as all fields
    /** @return an "or nothing" type equivalent to the current type as well as all fields
    */
    AbstractDataProviderType getDeepOrNothingType() {
        if (or_nothing_type) {
            return self;
        }
        # recursively return "or nothing" typed fields in any case
        HashDataType src = lazy_fields ? getFieldSource() : self;
        HashDataType rv = QoreDataType::getOrNothingType();
        remove rv.building_source;
        remove rv.lazy_fields;
        remove rv.lazy_fields_run;
        map rv.fields{$1.key} = $1.value.getOrNothingType(), src.fields.pairIterator();
        # no field is mandatory
        remove rv.optional_members;
        return rv;
    }

    #! Post process added fields
    /** do not allow unnamed fields if any fields are added manually and no default other field type has been set
        manually

        @since DataProvider 3.0
    */
    private postProcessAddedField(AbstractDataField field) {
        if (optional_members) {
            remove optional_members{field.getName()};
        }
        if (default_other_field_type && !manual_default_other_field_type) {
            remove default_other_field_type;
        }
        *bool dyn = field.getAttributes().dynamic;
        # do not run getDefaultValue() for dynamic fields; do not generate a default value for "or nothing" types
        if (!dyn) {
            if (!or_nothing_type || optional_by_defaults) {
                if (exists (auto val = field.getDefaultValue())) {
                    if ((type == AutoHashType) && !required_fields) {
                        # a record whose fields all have default values is optional
                        setOptionalByDefaults(True);
                    }
                    default_value{field.getName()} = val;
                    if (!default_value_needs_check) {
                        default_value_needs_check = True;
                    }
                } else if (field.isMandatory()) {
                    # Record mandatory fields even before a default is added. Otherwise a later default
                    # incorrectly makes the container optional when the mandatory field came first.
                    if (type == AutoHashOrNothingType) {
                        # the record was made optional by the defaults of the fields added before
                        setOptionalByDefaults(False);
                    }
                    required_fields = True;
                }
            }
        } else if (!tags.dynamic) {
            tags.dynamic = True;
        }
    }

    #! Makes a mandatory record type optional, or an optional one mandatory again, as its fields' defaults require
    /** The type then describes the values it accepts as an "or nothing" type created optional does: it accepts
        @ref nothing and, unless the \c qore.no_null option is set, @ref null, and it supports no options.  Its name
        is not changed, since it identifies the type's presentation.

        @param optional @ref True to make the type optional, @ref False to make it mandatory again
    */
    private setOptionalByDefaults(bool optional) {
        optional_by_defaults = optional;
        if (optional) {
            type = AutoHashOrNothingType;
            or_nothing_type = True;
            base_type_hash{NT_NOTHING} = True;
            accept_type_hash_simple."nothing" = accept_type_hash."nothing" = True;
            return_type_hash_simple."nothing" = return_type_hash."nothing" = True;
            if (!options."qore.no_null") {
                accept_type_hash_simple."null" = accept_type_hash."null" = True;
            } else {
                refuseNull();
            }
            return;
        }
        type = AutoHashType;
        or_nothing_type = False;
        remove base_type_hash{NT_NOTHING};
        remove accept_type_hash_simple."nothing";
        remove accept_type_hash."nothing";
        remove accept_type_hash_simple."null";
        remove accept_type_hash."null";
        remove return_type_hash_simple."nothing";
        remove return_type_hash."nothing";
    }

    #! adds a field to the type
    private addFieldIntern(AbstractDataField field) {
        # a field added to a frozen or shared type is shared as well (qore#7728)
        if (frozen || SandboxManager::isSharedObject(self)) {
            freezeHeld(field);
        }
        postProcessAddedField(fields{field.getName()} = field);
    }

    #! adds a field to the type from a typed hash member
    private addFieldIntern(Qore::Reflection::TypedHashMember mem) {
        addFieldIntern(new QoreDataField(mem));
    }

    #! Set the "required_fields" flag if any fields are mandatory
    private scanFieldsForRequired() {
        if (hasRequiredField(fields)) {
            required_fields = True;
        }
    }

    private:internal static bool hasRequiredField(hash<string, AbstractDataField> candidate) {
        foreach AbstractDataField field in (candidate.iterator()) {
            if (field.isMandatory()) {
                return True;
            }
        }
        return False;
    }
}
}

namespace Priv {
#! What the comparison of two types with isAssignableFrom() found so far
/** A type that more than one field or alternative refers to is compared with the same type once: without the results,
    the work doubles with every level of such types.  The state belongs to the outermost call in the thread, which
    removes it on every way out.

    A pair of hash types that is being compared counts as accepted, so that the comparison of recursive types ends.  A
    refusal does not depend on that: the comparison only asks if all fields or if any alternative can be assigned, so
    a pair that is refused although the pairs in progress count as accepted is refused in any case.  An accepted pair
    can depend on a pair that is still in progress; therefore all pairs accepted since a pair was begun are forgotten
    when that pair is refused, and are compared again if they are needed.

    The size is bounded by the number of different pairs of types that the two compared types refer to
*/
hashdecl TypeComparison {
    #! The results by pair; see get_type_pair()
    hash<string, bool> results = {};

    #! The accepted pairs and the pairs in progress in the order in which they were added
    list<string> accepted = ();

    #! The number of alternatives of unions that a type was compared with
    int alternatives = 0;

    #! If the comparison opened the identities of types and so must remove them
    bool own_identities = False;
}

#! What identifies the types of hashdecls while types are compared or described; see get_type_identity()
hashdecl TypeIdentities {
    #! The hashdecls seen by path; hashdecls of different Program objects can have the same path
    hash<string, list<TypedHash>> hashdecls = {};

    #! The class HashDeclDataType, once a type of a hashdecl is seen
    *Class hashdecl_class;
}

#! The most alternatives of unions that types are compared with in one comparison
/** Each alternative of a union is compared with the alternatives of the other until one accepts it, so the work can be
    the product of their numbers: this is enough for two unions with 128 alternatives in any order
*/
const int MaxComparedAlternatives = 16384;

#! The comparison of types that is running in this thread, if any
thread_local *hash<TypeComparison> type_comparison;

#! The identities of the types of hashdecls in this thread, if any types are compared or described
/** The state belongs to the outermost call that opened it, which removes it on every way out; a
    DataTypeGraphBuilder keeps its own, as the types that it adds share one table
*/
thread_local *hash<TypeIdentities> type_identities;

#! Opens the identities of types if there are none in this thread
/** @return @ref True if the caller must remove the state when it ends, without a call, as a call can fail at the stack
    limit
*/
bool sub open_type_identities() {
    if (type_identities) {
        return False;
    }
    type_identities = <TypeIdentities>{};
    return True;
}

#! Opens a comparison of types if none is running in this thread
/** @return @ref True if the caller has the outermost call and must remove the state when it ends
*/
bool sub open_type_comparison() {
    if (type_comparison) {
        return False;
    }
    bool own_identities = open_type_identities();
    on_error if (own_identities) {
        remove type_identities;
    }
    type_comparison = <TypeComparison>{
        "own_identities": own_identities,
    };
    return True;
}

#! Ends a comparison that needs too many alternatives of unions; the types can be compatible or not
/** @param type the union that was being compared
*/
sub refuse_type_comparison(QoreUnionDataType type) {
    throw "TYPE-COMPARISON-ERROR", sprintf("the types are too large to compare: there is no result after %d comparisons "
        "with alternatives of unions, the most for two types; the last union, %y, has %d alternatives",
        MaxComparedAlternatives, get_type_text_shown(type.getName()), type.getUnionTypes().size());
}

#! Returns the key of a pair: the identity of the type assigned to and of the type assigned, in this order
string sub get_type_pair(AbstractDataProviderType target, object source) {
    return get_type_identity(target) + ">" + get_type_identity(source);
}

#! Returns a string that identifies a type that is described or converted as long as the identities are open
/** The type of a hashdecl member is a new object each time that it is read, so a hashdecl that refers to itself has no
    end of type objects; the types that only the declaration of a hashdecl makes are the same type.  A type that was
    given anything else, such as options, tags or constraints, is described differently and is only the same as itself

    @param type the type to identify
*/
string sub get_described_identity(AbstractDataProviderType type) {
    return type instanceof HashDeclDataType && cast<HashDeclDataType>(type).isAsDeclared()
        ? get_type_identity(type)
        : get_object_unique_hash(type);
}

#! Returns a string that identifies a type as long as the identities are open; see open_type_identities()
/** @param type an
    @ref DataProvider::AbstractDataProviderType "AbstractDataProviderType" or a @ref Qore::Reflection::Type "Type"
*/
string sub get_type_identity(object type) {
    # the type of a hashdecl member is a new object each time that it is read; it is identified by the hashdecl and by
    # the name, which shows if it accepts no value; a subclass can have other fields than the hashdecl
    if (type instanceof HashDeclDataType && is_hashdecl_class(Class::getClass(type))) {
        HashDeclDataType hashdecl_type = cast<HashDeclDataType>(type);
        TypedHash hd = hashdecl_type.getTypedHash();
        if (is_derived_typed_hash(hd)) {
            # an object of a class derived from TypedHash answers for itself what it is equal to
            return get_object_unique_hash(type);
        }
        string path = hd.getPathName();
        list<TypedHash> known = type_identities.hashdecls{path} ?? ();
        foreach TypedHash other in (known) {
            if (hd.isEqual(other)) {
                # the string names the object and not its place: other identities can be opened while this one is in use
                return get_object_unique_hash(other) + "#" + hashdecl_type.getName();
            }
        }
        type_identities.hashdecls{path} = known + hd;
        return get_object_unique_hash(hd) + "#" + hashdecl_type.getName();
    }
    # never used again for another object
    return get_object_unique_hash(type);
}

#! The path of the class TypedHash
const TypedHashClassPath = Class::forName("Reflection::TypedHash").getPathName();

#! Returns @ref True if the class of the object is derived from TypedHash
bool sub is_derived_typed_hash(TypedHash hd) {
    Class cls = Class::getClass(hd);
    return cls.getPathName() != TypedHashClassPath;
}

#! Returns the members of a hashdecl, with those of the hashdecls that it inherits first
/** A member that is declared again has the declaration of the hashdecl that inherits it
*/
list<TypedHashMember> sub get_hashdecl_members(TypedHash hd) {
    hash<string, TypedHashMember> rv = {};
    if (*TypedHash parent = hd.getParentTypedHash()) {
        # variables that always have a type here and below; see assign_type_value()
        TypedHash inherited = parent;
        foreach TypedHashMember member in (get_hashdecl_members(inherited)) {
            rv{member.getName()} = member;
        }
    }
    foreach TypedHashMember member in (hd.getMembers()) {
        rv{member.getName()} = member;
    }
    return rv.values();
}

#! Returns @ref True if the class is HashDeclDataType itself and not a subclass
/** @param cls the class; classes of different Program objects can have the same path, so the class itself is compared
*/
bool sub is_hashdecl_class(Class cls) {
    if (!type_identities.hashdecl_class) {
        # an object made here has the class of this module
        type_identities.hashdecl_class = Class::getClass(new HashDeclDataType(Type::getType(<TypeComparison>{})));
    }
    # a variable that always has a type; see assign_type_value()
    Class own = type_identities.hashdecl_class;
    return cls.isEqual(own);
}

#! Stores a pair as accepted
sub accept_type_pair(string pair) {
    type_comparison.accepted += pair;
    type_comparison.results{pair} = True;
}
}
