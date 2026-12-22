# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore HashDataType class definition

/** HashDataType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Opaque RAII guard for a process-private reference held out-of-band in Priv::DataProviderOpaqueRefTable (qore#7279, qore#8992)
/** Keeps live mutable schema objects out of the published object graph of shared DataProvider types without
    adding a destructor to @ref HashDataType or its subclasses (whose defining Program may already be deleted when
    DataProvider's type cache tears down at process exit).  Because this class is \c final and defined in the
    DataProvider module, its destructor runs solely in DataProvider's Program and relies on Qore object reference
    counting to keep the backing entry alive across @ref HashDataType::copy() and concurrent readers.

    Entries are isolated by an unforgeable caller-owned \a owner_key object whose identity
    (@ref Qore::get_object_unique_hash() "get_object_unique_hash()") is verified on every lookup and document
    promotion.

    @since DataProvider 3.28
*/
public final class DataProviderOpaqueRefGuard {
    private:internal {
        #! Opaque integer token in Priv::DataProviderOpaqueRefTable
        int token;
    }

    private:internal constructor(int tok) {
        token = tok;
        # Marked shared without a vouch (checked = False): its only declared member is an int, so published-object
        # checks inspect it directly and pass in both host and governed contexts (qore#7279, qore#8992).
        if (SandboxManager::createsSharedObjects()) {
            SandboxManager::shareObject(self, False);
        }
    }

    private:internal copy() {
        throw "DATA-PROVIDER-OPAQUE-REF-ERROR", "DataProviderOpaqueRefGuard objects cannot be copied directly";
    }

    #! Releases this guard's entry from Priv::DataProviderOpaqueRefTable (reads only; never mutates self)
    destructor() {
        Priv::DataProviderOpaqueRefTable::release(token);
    }

    #! Creates a new guard holding \a items and optional auxiliary \a payload isolated under \a owner_key
    /** @param owner_key unforgeable capability object owned by the calling module
        @param items list of values (objects are held weakly while any \a live_docs remain alive, and promoted to
        strong references by promoteDocument())
        @param live_docs optional list of live owning document objects; the caller holds strong references to them
        across this call so none can be destroyed and run promoteDocument() before registration finishes
        @param payload optional auxiliary value (such as a path string or restored document owner list)
    */
    static DataProviderOpaqueRefGuard create(object owner_key, list<auto> items, *list<object> live_docs,
            auto payload) {
        if (!SandboxManager::isImmediateCallerModule("RestSchemaValidator")
                && !SandboxManager::isImmediateCallerModule("OpenApi3")) {
            throw "SANDBOX-OBJECT-ACCESS-ERROR",
                "DataProviderOpaqueRefGuard is reserved for trusted REST schema modules";
        }
        int tok = Priv::DataProviderOpaqueRefTable::alloc(owner_key, items, live_docs, payload);
        on_error Priv::DataProviderOpaqueRefTable::release(tok);
        return new DataProviderOpaqueRefGuard(tok);
    }

    #! Returns the stored \c items and \c payload if \a owner_key matches and all weak object items are alive
    /** @return hash with keys \c items (\c list<auto>) and \c payload (\c auto), or @ref nothing if any weak
        object item has expired or the entry is gone
        @throw SANDBOX-OBJECT-ACCESS-ERROR caller is not a trusted REST schema module or \a owner_key does not match
    */
    *hash<auto> get(object owner_key) {
        if (!SandboxManager::isImmediateCallerModule("RestSchemaValidator")
                && !SandboxManager::isImmediateCallerModule("OpenApi3")) {
            throw "SANDBOX-OBJECT-ACCESS-ERROR",
                "DataProviderOpaqueRefGuard is reserved for trusted REST schema modules";
        }
        return Priv::DataProviderOpaqueRefTable::lookup(token, owner_key);
    }

    #! Promotes all weak entries owned by \a owner_key and associated with \a doc to strong references
    static nothing promoteDocument(object owner_key, object doc) {
        if (!SandboxManager::isImmediateCallerModule("RestSchemaValidator")
                && !SandboxManager::isImmediateCallerModule("OpenApi3")) {
            throw "SANDBOX-OBJECT-ACCESS-ERROR",
                "DataProviderOpaqueRefGuard is reserved for trusted REST schema modules";
        }
        Priv::DataProviderOpaqueRefTable::promoteDocument(owner_key, doc);
    }
}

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
*/
public class HashDataType inherits QoreDataType {
    private {
        #! Fields
        hash<string, AbstractDataField> fields;

        #! Optional opaque reference guard passed to field_loader so pending loaders keep mutable schema objects out
        #! of the published object graph (declared before field_loader so shallow copy() copies the guard before
        #! field_loader) (qore#7279, qore#8992)
        transient *DataProviderOpaqueRefGuard field_loader_guard;

        #! Optional runtime-dependency holder (or container with unchecked schema refs) inspected by #8992 while lazy
        #! field loading is pending (qore#7279, qore#8992)
        transient auto field_loader_runtime_deps;

        #! Optional lazy field loader invoked on first field access (qore#7279)
        transient *code field_loader;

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
    }

    #! creates the object and assigns the name as the type
    constructor(string name = AutoHashType.getName(), *hash<auto> options, *hash<auto> tags,
            *hash<auto> default_value, *hash<NameDescInfo> attr)
            : QoreDataType(AutoHashType, options, tags, default_value, attr) {
        self.name = name;
    }

    #! creates the object and assigns the name as the given name or the base type's name
    constructor(Type base_type, *string name, *hash<auto> options, *hash<auto> tags, *hash<auto> default_value,
            *hash<NameDescInfo> attr)
            : QoreDataType(base_type, options, tags, default_value, attr) {
        self.name = name ?? base_type.getName();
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
    constructor(string name = AutoHashType.getName(), hash<string, AbstractDataField> fields, *hash<auto> options,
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
        map addFieldIntern($1), t.getMembers();
    }

    #! Copy and set new fields in the copy
    HashDataType copyWithFields(hash<string, AbstractDataField> fields) {
        HashDataType rv = copy();
        remove rv.field_loader;
        remove rv.field_loader_guard;
        remove rv.field_loader_runtime_deps;
        rv.fields = fields;
        return rv;
    }

    #! Sets a lazy field loader invoked on first field access (qore#7279, qore#8992)
    /** @param loader callable taking this HashDataType (and \a guard when given) and populating its fields; when
        \a guard is given, a non-capturing module-private function reference taking
        \c (HashDataType target, DataProviderOpaqueRefGuard guard)
        @param guard optional opaque reference guard kept on the type instead of a closure bound to a mutable schema
        object so published-object checks never traverse mutable schema state
        @param runtime_deps optional runtime-dependency holder inspected by published-object checks while the lazy
        loader is pending (cleared once fields are loaded)

        @since DataProvider 3.28
    */
    setFieldLoader(code loader, *DataProviderOpaqueRefGuard guard, auto runtime_deps) {
        checkChange("fields");
        field_loader_guard = guard;
        field_loader_runtime_deps = runtime_deps;
        field_loader = loader;
    }

    #! Returns @ref True if this type has a pending lazy field loader
    /** @since DataProvider 3.28
    */
    bool hasFieldLoader() {
        return exists field_loader;
    }

    #! Validates and freezes all fields on \a scratch before applying them to a frozen target (qore#7279, qore#8992)
    private validateLoadedFields(HashDataType scratch) {
        if (frozen && scratch.fields) {
            map freezeHeld($1), scratch.fields.iterator();
        }
    }

    #! Commits already-validated fields from \a scratch onto this type and clears the lazy loader (qore#7279)
    private commitLoadedFields(HashDataType scratch) {
        # For an unshared copy (e.g. resolveForRead()'s tmp, which may have copied a shared type mid-commit),
        # reset any partially populated fields/flags before applying scratch.fields so no stale state lingers
        if (!SandboxManager::isSharedObject(self)) {
            fields = {};
            remove default_value;
            default_value_needs_check = False;
            required_fields = False;
            if (optional_by_defaults) {
                setOptionalByDefaults(False);
            }
        }
        if (scratch.fields) {
            foreach AbstractDataField f in (scratch.fields.iterator()) {
                postProcessAddedField(fields{f.getName()} = f);
            }
        }
        # the loader is removed after every field is in place and before the guard: a reader that sees no loader
        # sees every field, and one that reads guard before loader still holds a live guard reference (qore#7279)
        remove field_loader;
        remove field_loader_guard;
        remove field_loader_runtime_deps;
    }

    #! Applies fields built on a scratch copy by a lazy field loader and clears the loader (qore#7279)
    /** @param scratch a scratch copy holding the newly built fields

        @since DataProvider 3.28
    */
    applyLoadedFields(HashDataType scratch) {
        checkChange("fields");
        validateLoadedFields(scratch);
        commitLoadedFields(scratch);
    }

    #! Ensures lazy fields are populated before serialization so serialized output is identical
    private:internal hash<auto> serializeMembers(*hash<auto> members) {
        HashDataType src = field_loader ? resolveForRead() : self;
        hash<auto!> rv = {
            "manual_default_other_field_type": src.manual_default_other_field_type,
            "has_default_other_field_type": src.has_default_other_field_type,
        };
        if (exists src.fields) {
            rv.fields = src.fields;
        }
        if (exists src.default_other_field_type) {
            rv.default_other_field_type = src.default_other_field_type;
        }
        if (exists src.default_value_needs_check) {
            rv.default_value_needs_check = src.default_value_needs_check;
        }
        if (exists src.required_fields) {
            rv.required_fields = src.required_fields;
        }
        if (exists src.optional_by_defaults) {
            rv.optional_by_defaults = src.optional_by_defaults;
        }
        if (exists src.required_groups) {
            rv.required_groups = src.required_groups;
        }
        return rv;
    }

    #! Invokes a lazy field loader (either opaque guard dispatcher or plain callable)
    private:internal static auto invokeFieldLoader(HashDataType target, code loader,
            *DataProviderOpaqueRefGuard guard) {
        if (guard) {
            return loader(target, guard);
        }
        loader(target);
        return NOTHING;
    }

    #! Populates lazy fields in place when the caller may update this object
    private ensureFields() {
        # another thread may remove the loader after the check: read guard BEFORE loader so a non-null loader always
        # observes its live guard (commitLoadedFields() removes field_loader before field_loader_guard)
        *DataProviderOpaqueRefGuard guard = field_loader_guard;
        *code loader = field_loader;
        if (!loader) {
            return;
        }
        invokeFieldLoader(self, loader, guard);
    }

    #! Returns this type with lazy fields populated, or a per-Program frozen copy when the caller cannot mutate this type
    private HashDataType resolveForRead() {
        # another thread may remove the loader after the check: read guard BEFORE loader so a non-null loader always
        # observes its live guard (commitLoadedFields() removes field_loader before field_loader_guard)
        *DataProviderOpaqueRefGuard guard = field_loader_guard;
        *code loader = field_loader;
        if (!loader) {
            return self;
        }
        # Only unrestricted code that no sandbox governs and whose creations record no provenance may populate a shared
        # type in place: governed sandboxes without an isolation domain and Programs with restricting parse options
        # still attach provenance to newly built fields, which #8992 refuses on shared types
        if (canChangeSelf()
                && (!SandboxManager::isSharedObject(self)
                    || (!SandboxManager::isSandboxed() && !SandboxManager::recordsCreationProvenance()))) {
            auto rv = invokeFieldLoader(self, loader, guard);
            return rv instanceof HashDataType ? rv : self;
        }
        if (*HashDataType cached = SandboxManager::getProgramCacheValue(self, "lazy_resolved")) {
            return cached;
        }
        HashDataType tmp = copy();
        *DataProviderOpaqueRefGuard tmp_guard = tmp.field_loader_guard;
        *code tmp_loader = tmp.field_loader;
        if (!tmp_loader) {
            return self;
        }
        auto rv = invokeFieldLoader(tmp, tmp_loader, tmp_guard);
        HashDataType resolved = rv instanceof HashDataType ? rv : tmp;
        # the fields that a caller that cannot change this type gets are private to it but read-only, as the fields of
        # a shared type are for every caller
        resolved.freezeForCaller();
        SandboxManager::setProgramCacheValue(self, "lazy_resolved", resolved);
        return resolved;
    }

    #! Returns the fields of the type, resolving any pending lazy loader safely for shared and sandboxed callers
    private *hash<string, AbstractDataField> resolveFields() {
        return resolveForRead().fields;
    }

    #! Makes a copy of the type that belongs to the code that makes it
    /** The copy is not a shared object (see AbstractDataProviderType::copy(), which resets its shared and frozen
        state): what the class does for a type that is a shared object keeps no state of its own.  getDefaultValue()
        records the check of the default value in an update scope for such a type, and the result is the same for the
        copy, which has the same fields and default value, and which records the next result as an ordinary type; the
        types and fields that it holds are those of the original, and those added to it are frozen only if it is
        frozen (qore#7728, qore#7667)
    */
    copy() {
        # If the original already cleared field_loader concurrently, drop any copied guard/runtime_deps so the copy
        # does not keep stale lazy-loader references alive
        if (!field_loader) {
            remove field_loader_guard;
            remove field_loader_runtime_deps;
        }
    }

    #! Sets the default field type for unlisted fields
    setDefaultOtherFieldType(*AbstractDataProviderType default_other_field_type) {
        checkChange("fields");
        # a type that a frozen type holds is shared as well (qore#7728); one that cannot be is refused before it is
        # set (qore#7740)
        if (default_other_field_type && frozen) {
            freezeHeld(default_other_field_type);
        }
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
        return has_default_other_field_type;
    }

    #! Returns the default field type for undeclared fields, if any
    *AbstractDataProviderType getDefaultOtherFieldType() {
        return default_other_field_type;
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
        ensureFields();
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
        *hash<string, AbstractDataField> f = resolveFields();
        foreach AbstractDataField field in (f.iterator()) {
            if (!field.getType().isOrNothingType() && !exists field.getDefaultValue()) {
                return;
            }
        }
        # the type is changed only here, so a call that changes nothing is not refused
        checkChange("fields");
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

        @note The default value is checked against the type when it is first read, and the result is kept for every
        caller of the type: a default value that the type refuses is removed.  A check that fails in the context of
        its caller (see the exceptions above) is not kept, and neither is a failed check by a caller that a sandbox
        governs, which gets no default value from that call, as its sandbox can deny something to the code of the
        type (qore#7734)
    */
    *hash<auto> getDefaultValue() {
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
    #! of its caller, whatever the value: an exhausted stack or a cancelled thread; see getDefaultValue()
    private:internal static bool isContextError(string err) {
        return err == "STACK-LIMIT-EXCEEDED" || err == "THREAD-CANCELLED";
    }

    #! Returns the value if the value can be assigned to the type
    /** @param input_value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type
        @throw MISSING-VALUE-ERROR a required field is absent and has no default
    */
    auto acceptsValue(auto input_value) {
        if (field_loader) {
            HashDataType resolved = resolveForRead();
            if (resolved !== self) {
                return resolved.acceptsValueCore(input_value);
            }
        }
        return acceptsValueCore(input_value);
    }

    #! Core hash value validation against this instance's resolved fields, optionality, and default_other_field_type
    private:internal auto acceptsValueCore(auto input_value) {
        *hash<string, AbstractDataField> f = fields;
        # specific check to provide a better error message in case of a missing argument
        on_error if (!exists input_value && f && $1.err == "TYPE-VALUE-ERROR") {
            rethrow "MISSING-VALUE-ERROR", sprintf("No input value provided for hash type %y with defined fields: "
                "%y: %s", getName(), keys f, $1.desc);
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
        } else if (or_nothing_type && !optional_by_defaults) {
            # a missing optional record is nothing; a record made optional by its fields' default values (see
            # setOptionalByDefaults()) is the record of the default values
            return;
        }
        *hash<auto> value_copy = value;
        # check fields if any are defined
        foreach AbstractDataField field in (f.iterator()) {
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
                    throw "MISSING-VALUE-ERROR", sprintf("Error in type %y: required field %y is absent",
                        getName(), key);
                }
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
            if (default_other_field_type) {
                if (has_default_other_field_type) {
                    foreach hash<auto> i in (value_copy.pairIterator()) {
                        try {
                            value{i.key} = default_other_field_type.acceptsValue(i.value);
                        } catch (hash<ExceptionInfo> ex) {
                            rethrow AbstractDataProviderType::getRefusalErrorCode(ex.err, exists i.value),
                                sprintf("Error in type %y default field %y: %s: %s", getName(), i.key, ex.err,
                                ex.desc);
                        }
                    }
                } else {
                    value += value_copy;
                }
            } else if (f) {
                throw "TYPE-VALUE-ERROR", sprintf("Error in type %y: unsupported fields in value: %s; known "
                    "fields: %y", getName(), AbstractDataProvider::getErrorNames(keys value_copy), keys f);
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
    */
    bool isAssignableFrom(AbstractDataProviderType t) {
        # a recursive type compares a pair of types again while the pair is being compared; the pair is assignable as
        # far as the comparison in progress goes, so that the comparison of two recursive types terminates
        string pair = get_object_unique_hash(self) + ":" + get_object_unique_hash(t);
        if (assignable_pairs{pair}) {
            return True;
        }
        assignable_pairs{pair} = True;
        on_exit remove assignable_pairs{pair};
        HashDataType src = field_loader ? resolveForRead() : self;
        *hash<string, AbstractDataField> self_fields = src.fields;
        *hash<string, AbstractDataField> other_fields = t.getFields();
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
                if (!src.default_other_field_type) {
                    return False;
                }
                if (src.has_default_other_field_type) {
                    return True;
                }
                foreach AbstractDataField other_field in (other_fields.iterator()) {
                    if (!src.default_other_field_type.isAssignableFrom(other_field.getType())) {
                        return False;
                    }
                }
            }
        }
        return QoreDataType::isAssignableFrom(t);
    }

    #! Adds a set of fields from a hash
    /** @param new_fields a hash keyed by field name where values are hashes that can be processed by
        @ref QoreDataField::constructor(hash\\<auto\\>) "QoreDataField::constructor(hash<auto>)"

        @since DataProvider 3.0
    */
    HashDataType addQoreFields(hash<auto> new_fields) {
        checkChange("fields");
        ensureFields();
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
            if (frozen) {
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
        list<object> rv = fields ? (map $1, fields.iterator()) : ();
        if (default_other_field_type) {
            push rv, default_other_field_type;
        }
        return rv;
    }

    #! Marks the fields of the type and their types as shared; see AbstractDataProviderType::freeze()
    private freezeImpl() {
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
        checkChange("fields");
        ensureFields();
        addFieldIntern(field);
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
        # the fields of a frozen type are shared as well (qore#7728), and are checked before the type is changed, so
        # that a refusal leaves it, and its lazy field loader, as it was (qore#8992, qore#7279)
        if (frozen) {
            map freezeHeld($1), fields.iterator();
        }
        remove field_loader;
        remove field_loader_guard;
        remove field_loader_runtime_deps;
        self.fields = fields;
        if (type == AutoHashType) {
            scanFieldsForRequired();
        }
        return self;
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
        # the fields of a frozen type are shared as well (qore#7728), and are checked before the type is changed, so
        # that a refusal leaves it as it was (qore#8992)
        if (frozen) {
            map freezeHeld($1), fields;
        }
        remove field_loader;
        remove field_loader_guard;
        remove field_loader_runtime_deps;
        self.fields = {};
        remove default_value;
        default_value_needs_check = False;
        required_fields = False;
        if (optional_by_defaults) {
            setOptionalByDefaults(False);
        }
        map addFieldIntern($1), fields;
        return self;
    }

    #! Adds a field to the type from a typed hash member
    HashDataType addField(Qore::Reflection::TypedHashMember mem) {
        checkChange("fields");
        ensureFields();
        addFieldIntern(mem);
        return self;
    }

    #! Replaces an existing field with a new definition
    HashDataType replaceField(AbstractDataField field) {
        checkChange("fields");
        ensureFields();
        if (!fields{field.getName()}) {
            throw "REPLACE-FIELD-ERROR", sprintf("Field %y cannot be replaced, as it does not exist",
                field.getName());
        }
        addFieldIntern(field);
        return self;
    }

    #! Adds or replaces a field with a new definition
    HashDataType addOrReplaceField(AbstractDataField field) {
        checkChange("fields");
        ensureFields();
        addFieldIntern(field);
        return self;
    }

    #! Returns the given field, if present, or @ref nothing if not
    *AbstractDataField getField(string name) {
        return (field_loader ? resolveFields() : fields){name};
    }

    #! Returns the fields of the data structure; if any
    *hash<string, AbstractDataField> getFields() {
        return field_loader ? resolveFields() : fields;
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
        rv.constraints = constraints;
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
        hash<DataTypeInfo> rv = QoreDataType::getInfo(simple);
        # a reference in a type graph description describes nothing else
        if (rv.type_ref) {
            return rv;
        }
        if (!field_loader && !fields && default_other_field_type) {
            rv.default_field_type_info = default_other_field_type.getInfo(simple);
        }
        if (required_groups) {
            rv.required_groups = required_groups;
        }
        return rv;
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
        hash<DataTypeInfo> rv = QoreDataType::getConfigInfo();
        if (!field_loader && !fields && default_other_field_type) {
            rv.default_field_type_info = default_other_field_type.getInfo();
        }
        return rv;
    }

    #! Returns an "or nothing" type equivalent to the current type
    /** A record type made optional by the default values of its fields (see setOptionalByDefaults()) is already
        optional; as for any other type, the type returned is named as an "or nothing" type

        @return an "or nothing" type equivalent to the current type
    */
    AbstractDataProviderType getOrNothingType() {
        if (!optional_by_defaults) {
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
        return optional_by_defaults ? self : QoreDataType::getMandatoryType();
    }

    #! Returns an "or nothing" type equivalent to the current type as well as all fields
    /** @return an "or nothing" type equivalent to the current type as well as all fields
    */
    AbstractDataProviderType getDeepOrNothingType() {
        if (field_loader) {
            HashDataType resolved = resolveForRead();
            if (resolved !== self) {
                return resolved.getDeepOrNothingType();
            }
        }
        if (or_nothing_type) {
            return self;
        }
        # recursively return "or nothing" typed fields in any case
        HashDataType rv = QoreDataType::getOrNothingType();
        remove rv.field_loader;
        remove rv.field_loader_guard;
        remove rv.field_loader_runtime_deps;
        map rv.fields{$1.key} = $1.value.getOrNothingType(), fields.pairIterator();
        return rv;
    }

    #! Post process added fields
    /** do not allow unnamed fields if any fields are added manually and no default other field type has been set
        manually

        @since DataProvider 3.0
    */
    private postProcessAddedField(AbstractDataField field) {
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
        # a field added to a frozen type is shared as well (qore#7728)
        if (frozen) {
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
        foreach AbstractDataField field in (fields.iterator()) {
            if (field.isMandatory()) {
                required_fields = True;
                return;
            }
        }
    }
}
}

namespace Priv {
#! The pairs of hash types being compared by HashDataType::isAssignableFrom() in this thread
thread_local hash<string, bool> assignable_pairs;

#! Module-private table backing DataProvider::DataProviderOpaqueRefGuard (qore#7279, qore#8992)
/** Entries are 1:1 with DataProviderOpaqueRefGuard instances (Qore object refcounting on the final guard class
    replaces manual retain/release refcounting), isolated by caller capability key (owner_hash), and held weakly
    while any owning live_docs remain alive so static table entries never form uncollectable GC root cycles.
*/
class DataProviderOpaqueRefTable {
    private:internal {
        static Mutex lock();
        static int next_token = 0;
        static hash<string, hash<auto>> entries = {};
        static hash<string, hash<string, bool>> by_doc = {};
    }

    static int alloc(object owner_key, list<auto> items, *list<object> live_docs, auto payload) {
        string owner_hash = get_object_unique_hash(owner_key);
        *list<string> doc_keys;
        if (live_docs) {
            hash<string, bool> seen = {};
            foreach object d in (live_docs) {
                string dk = owner_hash + ":" + get_object_unique_hash(d);
                seen{dk} = True;
            }
            if (seen) {
                doc_keys = keys seen;
            }
        }
        AutoLock al(lock);
        int tok = ++next_token;
        string key = string(tok);
        hash<auto!> entry = {
            "owner_hash": owner_hash,
            "payload": payload,
        };
        if (doc_keys) {
            hash<auto!> weak_map = {};
            list<bool> is_obj = ();
            for (int i = 0; i < items.size(); ++i) {
                if (items[i] instanceof object) {
                    weak_map{string(i)} := items[i];
                    push is_obj, True;
                } else {
                    weak_map{string(i)} = items[i];
                    push is_obj, False;
                }
            }
            entry.items_weak = weak_map;
            entry.items_is_obj = is_obj;
            entry.doc_keys = doc_keys;
            foreach string dk in (doc_keys) {
                by_doc{dk}{key} = True;
            }
        } else {
            entry.items_strong = items;
        }
        entries{key} = entry;
        return tok;
    }

    static nothing promoteDocument(object owner_key, object doc) {
        *Mutex l = lock;
        if (!l || !exists entries || !exists by_doc) {
            return;
        }
        string dk = get_object_unique_hash(owner_key) + ":" + get_object_unique_hash(doc);
        # Defer dropping any partial strong refs until after lock is released so destructor cascades cannot re-enter
        list<auto> deferred_drop = ();
        {
            AutoLock al(l);
            if (!exists entries || !exists by_doc) {
                return;
            }
            *hash<string, bool> toks = remove by_doc{dk};
            if (!toks) {
                return;
            }
            foreach string key in (keys toks) {
                if (!exists entries{key}) {
                    continue;
                }
                hash<auto> entry = entries{key};
                if (exists entry.items_weak && !exists entry.items_strong) {
                    list<auto> strong = ();
                    list<bool> is_obj = entry.items_is_obj;
                    bool all_alive = True;
                    for (int i = 0; i < is_obj.size(); ++i) {
                        auto v = entry.items_weak{string(i)};
                        if (is_obj[i] && !(v instanceof object)) {
                            all_alive = False;
                            break;
                        }
                        push strong, v;
                    }
                    if (all_alive) {
                        entry.items_strong = strong;
                    } else if (strong) {
                        push deferred_drop, strong;
                    }
                    remove entry.items_weak;
                    remove entry.items_is_obj;
                }
                if (entry.doc_keys) {
                    foreach string other_dk in (entry.doc_keys) {
                        if (other_dk != dk && exists by_doc{other_dk}) {
                            remove by_doc{other_dk}{key};
                            if (!by_doc{other_dk}) {
                                remove by_doc{other_dk};
                            }
                        }
                    }
                    remove entry.doc_keys;
                }
                entries{key} = entry;
            }
        }
    }

    static nothing release(int token) {
        *Mutex l = lock;
        if (!l || !exists entries) {
            return;
        }
        # Drop any removed entry outside lock so destructor cascades cannot re-enter DataProviderOpaqueRefTable::lock.
        *hash<auto> dropped;
        {
            AutoLock al(l);
            string key = string(token);
            if (!exists entries || !exists entries{key}) {
                return;
            }
            dropped = remove entries{key};
            if (dropped.doc_keys && exists by_doc) {
                foreach string dk in (dropped.doc_keys) {
                    if (exists by_doc{dk}) {
                        remove by_doc{dk}{key};
                        if (!by_doc{dk}) {
                            remove by_doc{dk};
                        }
                    }
                }
            }
        }
    }

    static *hash<auto> lookup(int token, object owner_key) {
        *Mutex l = lock;
        if (!l || !exists entries) {
            return NOTHING;
        }
        string caller_owner = get_object_unique_hash(owner_key);
        # Defer dropping any partial strong refs until after lock is released so destructor cascades cannot re-enter
        list<auto> deferred_drop = ();
        {
            AutoLock al(l);
            string key = string(token);
            if (!exists entries || !exists entries{key}) {
                return NOTHING;
            }
            hash<auto> entry = entries{key};
            if (entry.owner_hash != caller_owner) {
                throw "SANDBOX-OBJECT-ACCESS-ERROR", "unauthorized access to DataProviderOpaqueRefGuard";
            }
            if (exists entry.items_strong) {
                return {
                    "items": entry.items_strong,
                    "payload": entry.payload,
                };
            }
            if (exists entry.items_weak) {
                list<auto> out = ();
                list<bool> is_obj = entry.items_is_obj;
                for (int i = 0; i < is_obj.size(); ++i) {
                    auto v = entry.items_weak{string(i)};
                    if (is_obj[i] && !(v instanceof object)) {
                        if (out) {
                            push deferred_drop, out;
                        }
                        return NOTHING;
                    }
                    push out, v;
                }
                return {
                    "items": out,
                    "payload": entry.payload,
                };
            }
        }
        return NOTHING;
    }
}
}
