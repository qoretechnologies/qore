# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderTypeEntry.qc data provider type entry

/* DataProviderTypeEntry.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Data provider type entry info
public hashdecl DataProviderTypeEntryInfo {
    #! The name of the entry
    string name;

    #! The display name for the entry
    string display_name;

    #! A short description for the entry, plain text formatting
    string short_desc;

    #! The description of the entry
    string desc;

    #! The path to the entry including the name as the last element
    string path;

    #! @ref True if the entry has a type
    /** If @ref True then the type has the same name as the entry
    */
    bool has_type;

    #! @ref True if the entry is locked and therefore cannot be deleted or updated
    /** @note only type entries can be locked
    */
    bool locked = False;

    #! @ref True if the entry's type is a built-in type visible to tenant-isolated code (qore#10127)
    bool builtin = False;

    #! The names of any children
    *list<string> children;

    #! Epheremal ID for types
    *int epheremal_type_id;

    #! Free-form information related to the type
    *hash<auto> info;
}

#! the DataProviderTypeEntry class
/** The entries of the process-wide type cache (DataProvider::getTypeRoot()) are shared by the code of every
    %Program: code that is sandboxed or acts for sandboxed code cannot add, change, lock or remove them, nor create
    an entry with getCreateChild(), and gets \c DATA-PROVIDER-REGISTRATION-DENIED (see
    @ref sandbox_process_wide_registries); trusted code and the initialization of library code are not affected.  An
    entry that a %Program creates itself is not shared, and code can change it freely.
*/
public class DataProviderTypeEntry inherits Qore::Serializable {
    private {
        #! The path to this entry
        string path;

        #! The name of this entry
        string name;

        #! Children of this entry
        *hash<string, DataProviderTypeEntry> children;

        #! Names of attributes that can be referenced as children
        *hash<string, DataProviderTypeEntry> type_children;

        #! Names of attributes that can be referenced as children that have their own fields
        *hash<string, DataProviderTypeEntry> rec_children;

        #! The type at this location
        *AbstractDataProviderType type;

        #! @ref True if the entry is locked and therefore cannot be deleted or updated
        /** @note only type entries can be locked
        */
        bool locked = False;

        #! @ref True if this entry is a "parent" type; if the children were added atomically with this entry
        bool parent = False;

        #! @ref True if the entry's type is a built-in type visible to tenant-isolated code (qore#10127)
        bool builtin = False;

        #! Epheremal ID for the type
        *int epheremal_type_id;

        #! Free-form information related to the type
        *hash<auto> info;

        #! If epheremal IDs should be negative
        static bool neg;

        #! True if the entry is left by a registration that was rolled back, as it still held something then
        /** The type cache removes such an entry once it holds nothing (no type and no children); a registration
            that uses it since keeps it (qore#8961)
        */
        transient bool orphan = False;

        #! The type cache that the entry is attached to, if any, as a weak reference (qore#8950)
        /** The cache sets it when it attaches the entry and clears it when it detaches the entry or is destroyed; the
            weak reference does not keep the cache, which holds its entries
        */
        transient *DataProviderTypeCache type_cache;
    }

    private:internal {
        #! Sequence for epheremal IDs for types
        static Sequence seq(1);

        #! True if the entry is in the process-wide type cache, whose entries sandboxed code cannot change (qore#6744)
        transient bool shared = False;

        #! The fields of the types described, if the entries of the fields of the type are not stored (qore#10289)
        /** Set for the type of a field that has its entries at another place below the registered type, as a type that
            refers to itself has no end of field paths; the entries of its fields are made when they are asked for
        */
        *DataProviderTypeFieldTable field_table;

        #! The identity of the type in \c field_table
        *string field_identity;
    }

    #! Allocates a fresh ephemeral type ID respecting the sign mode (qore#9071)
    private static int nextTypeId() {
        return neg ? -seq.next() : seq.next();
    }

    #! Marks the entry as an entry of the process-wide type cache, whose entries sandboxed code cannot change
    /** The children of the entry, also the entries of the fields of its type, are marked too, as are the children
        that it creates later.  An entry cannot be unmarked.

        @since DataProvider 3.0
    */
    markShared() {
        shareEntry();
        # the entries of the fields of the type are entries of the process-wide cache as well (issue #7674)
        # both hashes, as a child can have the name of a field
        map $1.markShared(), type_children.iterator(), !$1.shared;
        map $1.markShared(), children.iterator(), !$1.shared;
    }

    #! Refuses a change of an entry of the process-wide type cache to sandboxed code (qore#6744)
    private:internal checkChange(*bool removal) {
        if (shared) {
            # Kept on caller-only check for qore#6948 part 1; value-aware check moves in qore#6948 part 2
            # after external trusted-thread callers migrate to building detached type values.
            DataProviderSandboxState::checkSharedRegistration("data provider type cache", "data provider type", path,
                removal);
        }
    }

    #! Marks the entry as an entry of the process-wide type cache
    /** Trusted code (code that creates shared objects, see SandboxManager::createsSharedObjects()) also marks the
        entry itself as a shared object (SandboxManager::shareObject()), so that restricted code cannot change, delete,
        copy or serialize it, also through its own methods; trusted code changes it as before (qore#8245)
    */
    private:internal shareEntry() {
        shared = True;
        # shareObject() only sets the mark, so marking an entry again changes nothing; a copy of an entry (see copy())
        # is not marked (qore#8245, qore#8950).  The mark of the cache's own entry vouches for nothing that it holds:
        # what it stores is published strictly when it is stored (freezeShared()), so it is not recorded as checked
        # (qore#8992)
        if (SandboxManager::createsSharedObjects()) {
            SandboxManager::shareObject(self, False);
        }
    }

    #! Publishes a type that trusted code places in the process-wide cache (qore#7728, qore#8245, qore#8992)
    /** Every caller of the cache gets the type: it is frozen (see AbstractDataProviderType::freeze()) and published
        (DataProviderSandboxState::publish()), which marks it, and every type and field that it reaches, as shared
        objects, so that restricted code that gets it from the cache cannot change, delete, copy or serialize it; the
        code that registered it still can.  It is published strictly: every other object that the type reaches must be
        frozen already, as every caller of the cache would share it (qore#8992).  It is published before the entry
        stores it, so that a publication that fails stores nothing.  The types of its fields are published with it if one
        of them isn't shared yet or the type refers to itself; otherwise they are shared already

        @param type the type
        @param table the fields of the type and of the types that it refers to

        @throw DATA-PROVIDER-REGISTRATION-DENIED the type reaches an object that is not frozen, or its publication was
        refused otherwise
    */
    private:internal freezeShared(AbstractDataProviderType type, DataProviderTypeFieldTable table) {
        if (shared) {
            # what every caller gets cannot be stored unpublished: code that cannot create shared objects (restricted,
            # or acting for restricted code) is refused, whatever its other checks admitted (qore#8245)
            if (!SandboxManager::createsSharedObjects()) {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("data provider type %y cannot be stored in the "
                    "process-wide type cache by code that is restricted or acts for restricted code", path);
            }
            # every type and field that it holds must be marked: one that sandboxed code created cannot be, and its
            # creator could delete it from the cache (qore#7740)
            Priv::freeze_for_shared(type);
            # it is marked as registered with what it holds first, with the value-aware check of a registration: a
            # type that trusted sandboxed code built of host and module declarations is accepted with what it holds
            # (ruling (b) of qore#6948), which the publication below then takes as registered; a refusal raises the
            # error of the catalog
            DataProviderSandboxState::markRegistration("type", path, type);
            # every caller of the cache gets the type: it is registered and frozen with every type and field that it
            # reaches (qore#7882, qore#8245), strictly: an object that it reaches and that the publication does not
            # freeze (one that a subclass holds in a member of its own) would be changeable by restricted code for
            # every other caller, so it refuses the type, before anything is marked or stored.  A type or field that
            # never passed such a check is walked, also one frozen before the registration, and a refused registration
            # records no check, so a retry is walked again.  The type is the root of the publication, which is always
            # walked, also if trusted code shared it before (qore#8992)
            DataProviderSandboxState::publish("data provider type", path, type, DataProviderSandboxState::TypeClasses,
                True);
            # the same for the types of the fields that the entries give, if the type does not reach one of them; the
            # table itself is kept only by the entries of a type that refers to itself
            list<AbstractDataProviderType> unshared = map $1, table.getTypes(), !SandboxManager::isSharedObject($1);
            if (!unshared && !table.isCyclic()) {
                return;
            }
            map Priv::freeze_for_shared($1), unshared;
            DataProviderSandboxState::markRegistration("type", path, table);
            DataProviderSandboxState::publish("data provider type", path, table,
                DataProviderSandboxState::TypeClasses + "DataProvider::DataProviderTypeFieldTable", True);
        }
    }

    #! Freezes the types and fields that the free-form information of the entry holds (qore#8992)
    /** As a type that the cache stores (see freezeShared(), with Priv::freeze_for_shared()): a frozen type or field
        shares the immutable values that it holds (a \c Type, a \c TypedHash, a \c TimeZone), which its publication
        does not freeze, as they are not types or fields; the hashes and lists of the information are walked, other
        values are left as they are
    */
    private:internal static freezeInfoTypes(auto v) {
        switch (v.typeCode()) {
            case NT_HASH:
                foreach auto e in (v.values()) {
                    DataProviderTypeEntry::freezeInfoTypes(e);
                }
                break;
            case NT_LIST:
                foreach auto e in (v) {
                    DataProviderTypeEntry::freezeInfoTypes(e);
                }
                break;
            case NT_OBJECT:
                # as the type of the entry (freezeShared()): also a type or field that was shared before shares what
                # it holds, and every type and field that it holds must be a shared object (qore#7740)
                if (v instanceof AbstractDataProviderType || v instanceof AbstractDataField) {
                    Priv::freeze_for_shared(v);
                }
                break;
        }
    }

    #! Returns a new child entry, marked shared if this entry is
    private:internal DataProviderTypeEntry newChild(string child) {
        DataProviderTypeEntry rv(path, child);
        # the child of an entry of a type cache is an entry of the cache (qore#8950)
        # the member holds the cache weakly and reads a destroyed cache as the destroyed object, which exists; a
        # variable of a type that accepts nothing takes a destroyed object as nothing (qore#9601)
        if (*DataProviderTypeCache cache = type_cache) {
            rv.type_cache := cache;
        }
        if (shared) {
            # the child is an entry of the process-wide cache before this entry stores it (qore#8245)
            rv.shareEntry();
        }
        return rv;
    }

    #! Creates the entry as a root node
    /**
    */
    constructor() {
        path = "/";
        name = "/";
    }

    #! Creates the entry as a child node
    /**
    */
    constructor(string path, string name) {
        if (path == "/") {
            self.path = "/" + name;
        } else {
            self.path = path + "/" + name;
        }
        self.name = name;
    }

    #! Returns the name of the entry
    string getName() {
        return name;
    }

    #! Returns the display name of the entry
    string getDisplayName() {
        return type ? type.getDisplayName() : path;
    }

    #! Returns the short description of the entry
    string getShortDescription() {
        return type ? type.getShortDescription() : "type entry group";
    }

    #! Returns the description of the entry
    string getDesc() {
        return type ? type.getDesc() : "type entry group";
    }

    #! Returns the path of the entry
    string getPath() {
        return path;
    }

    #! Returns True if the entry has a type
    bool hasType() {
        return exists type;
    }

    #! Returns @ref True if the entry's type is a built-in type visible to tenant-isolated code (qore#10127)
    bool isBuiltin() {
        return builtin;
    }

    #! Returns True if the entry is a "parent" entry, meaning that all children were added with this entry
    bool isParent() {
        return parent;
    }

    #! Returns the epheremal type ID
    /** @since DataProvider 3.0
    */
    *int getEpheremalTypeId() {
        return epheremal_type_id;
    }

    # process-wide registry getter (qore#8245)
    #! Returns free-form information related to the type, if any
    /** @note Not to be confused with getInfo()

        @since DataProvider 3.2.1
    */
    *hash<auto> getFreeFormInfo() {
        return info;
    }

    #! Returns the locked status
    /** @since DataProvider 3.0
    */
    bool isLocked() {
        return locked;
    }

    #! Returns the locked status and optionally throws an exception if locked
    /** @param throw_exception if @ref True then an exception is thrown if the entry is locked

        @since DataProvider 3.2.1
    */
    bool checkLocked(*bool throw_exception) {
        if (throw_exception && locked) {
            throw "TYPE-LOCK-ERROR", sprintf("Type entry %y is locked and cannot be modified", path);
        }
        return locked;
    }


    #! Locks the entry, so it can't be removed or changed
    /** @return the previous lock status

        @throw TYPE-LOCK-ERROR the entry cannot be locked, because it does not have a type
        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note
        - Locking is a one-way operation
        - An entry of a type cache is locked under the cache's write lock, so the call waits while another thread holds
          it (qore#8950)
    */
    bool lock() {
        checkChange();
        code change = bool sub () {
            if (!type) {
                throw "TYPE-LOCK-ERROR", sprintf("type entry %y cannot be locked, because it does not have a type",
                    path);
            }
            bool rv = locked;
            locked = True;
            return rv;
        };
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> rv = DataProviderTypeCachePrivate::changeEntry(cache, self, change);
            if (rv.routed) {
                return rv.value;
            }
        }
        return change();
    }

    #! Adds a child node to the entry
    /** @param child the name of the child node to add

        @throw CHILD-ERROR a child with the same name already exists
        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note The child of an entry of a type cache is created under the cache's write lock, so the call waits while
        another thread holds it, and is an entry of the cache (qore#8950)
    */
    addChild(string child) {
        checkChange();
        code change = sub () {
            if (children{child}) {
                throw "CHILD-ERROR", sprintf("%y already contains a child named %y", path, child);
            }
            children{child} = newChild(child);
        };
        if (*DataProviderTypeCache cache = type_cache) {
            if (DataProviderTypeCachePrivate::changeEntry(cache, self, change).routed) {
                return;
            }
        }
        change();
    }

    #! Sets the type for the entry
    /** @param type the type to set for this entry
        @param locked if the data type should be locked, prohibiting updates and deletions

        @return True if a new type was added, False if not

        @throw TYPE-ERROR a type has already been set for this entry
        @throw TYPE-ARG-ERROR the entry is an entry of a type cache, and the type is registered at another path
        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note An entry of a type cache (DataProviderTypeCache::getRoot() and the entries below it) is changed through
        the cache, as by DataProviderTypeCache::registerType() for its path: the type gets the path of the entry, its
        own code (getName(), getFields(), freeze()) runs outside the cache's lock unless the calling thread already
        holds the write lock, and the cache commits and indexes the type under its write lock
        (DataProviderTypeCache::size(), DataProviderTypeCache::lookupTypeEntryFromId(),
        DataProviderTypeCache::lookupTypeEntryFromPath()); an entry that is not in a type cache is changed alone
        (qore#8950, qore#9071)
    */
    bool setType(AbstractDataProviderType type, bool locked = False) {
        checkChange();
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> change = DataProviderTypeCachePrivate::setEntryType(cache, self, type,
                locked);
            if (change.routed) {
                return change.result;
            }
        }
        # a type that the caller may not publish in a shared entry is refused before any of its code runs (qore#6947)
        if (shared) {
            DataProviderSandboxState::checkPublishable("data provider type", path, type);
        }
        # an entry that is not in a type cache is changed alone; the name of the type is read first, for a refusal,
        # which calls no method of a type (qore#8950)
        string type_name = type.getName();
        if (!DataProviderTypeEntryPrivate::canSetType(self, type, type_name)) {
            return False;
        }

        # everything that can fail is done before the entry changes, so that a failure leaves it unchanged: the
        # entries of the type's fields first, so that a type whose fields fail is not published (qore#8950)
        DataProviderTypeFieldTable table = DataProviderTypeFieldTable::make(type, path, shared);
        hash<string, bool> stored = {};
        hash<Priv::DataProviderTypeEntryChildren> tc = getTypeChildren(table.getIdentity(), table, \stored);
        freezeShared(type, table);
        # the code of the type that ran (getFields(), freeze()) can have set a type on this entry, through the type
        # cache on this thread, whose lock is reentrant: checked again, with no code of the type running until the
        # entry is changed (qore#8950)
        if (!DataProviderTypeEntryPrivate::canSetType(self, type, type_name)) {
            return False;
        }
        self.type = type;
        # the built-in mark belongs to the type that is stored, not to the path: a (re)set type is not built-in
        # until the host marks it again, so a mark never outlives the type it was set on (qore#10127)
        builtin = False;
        self.locked = locked;
        epheremal_type_id = neg ? -seq.next() : seq.next();
        parent = True;
        setTypeChildren(tc);
        return True;
    }

    #! Sets or replaces the type for the entry
    /** @param type the type to set for this entry
        @param id optional epheremal type ID
        @param info optional additional free-form information related to the type

        @return the previous type or @ref NOTHING if the entry had no type

        @throw TYPE-LOCK-ERROR type entry cannot be replaced, because it is locked
        @throw TYPE-ARG-ERROR the entry is an entry of a type cache, and the type is registered at another path
        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note An entry of a type cache is changed through the cache, under its lock, as by
        DataProviderTypeCache::registerOrReplaceType() for its path: the cache indexes the type, and the ID of a
        replaced type no longer finds the entry; the call waits for the lock (see setType()) (qore#8950)
    */
    *AbstractDataProviderType setOrReplaceType(AbstractDataProviderType type, *int id, *hash<auto> info) {
        checkChange();
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> change = DataProviderTypeCachePrivate::setOrReplaceEntryType(cache, self,
                type, id, info);
            if (change.routed) {
                return change.old_type;
            }
        }
        # an entry that is not in a type cache is changed alone; a type that the caller may not publish in a shared
        # entry is refused before any of its code runs (qore#6947)
        if (shared) {
            DataProviderSandboxState::checkPublishable("data provider type", path, type);
            if (info) {
                DataProviderSandboxState::checkPublishable("data provider type information", path, info);
            }
        }
        DataProviderTypeEntryPrivate::checkReplaceType(self, type);
        # everything that can fail is done before the entry changes, so that a failure leaves it unchanged: the
        # entries of the type's fields first, so that a type whose fields fail is not published (qore#8950)
        DataProviderTypeFieldTable table = DataProviderTypeFieldTable::make(type, path, shared);
        hash<string, bool> stored = {};
        hash<Priv::DataProviderTypeEntryChildren> tc = getTypeChildren(table.getIdentity(), table, \stored);
        freezeShared(type, table);
        if (info && shared) {
            # every caller of the cache gets the information too: published before it is stored (qore#8245), strictly,
            # as the type: an object that it reaches must be a type or field, which the publication freezes, or frozen
            # already (qore#8992).  The types and fields that it holds are frozen first, as the type is, so that they
            # share the immutable values that they hold (shareHeldValues()), which the publication does not freeze
            freezeInfoTypes(info);
            DataProviderSandboxState::publish("data provider type information", path, info,
                DataProviderSandboxState::TypeClasses, True);
        }
        # the code of the type that ran can have set or locked a type on this entry, as in setType(): checked again,
        # and the type replaced read only now (qore#8950)
        DataProviderTypeEntryPrivate::checkReplaceType(self, type);
        *AbstractDataProviderType rv = self.type;
        self.type = type;
        if (!rv || type != rv) {
            epheremal_type_id = id ?? (neg ? -seq.next() : seq.next());
            # a different type is stored at this path: the built-in mark belonged to the old type and must not
            # carry to the new one, which the host marks again if it is built-in (qore#10127)
            builtin = False;
        }
        parent = True;
        self.info = info;
        setTypeChildren(tc);
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns information about this entry
    /** @param rec_children_only if @ref True, then only children with fields are returned

        @return information about this entry; the entry of a field below a type that refers to itself has no
        \c epheremal_type_id where the entries of the fields of the type are stored at another place (since
        %DataProvider 3.69)

        @note Not to be confused with @ref getFreeFormInfo()
    */
    hash<DataProviderTypeEntryInfo> getInfo(*bool rec_children_only) {
        hash<DataProviderTypeEntryInfo> rv = <DataProviderTypeEntryInfo>{
            "name": name,
            "display_name": getDisplayName(),
            "short_desc": getShortDescription(),
            "desc": getDesc(),
            "path": path,
            "has_type": exists type,
            "locked": locked,
            "builtin": builtin,
            "children": rec_children_only
                ? keys (getFieldNames(True) + children)
                : keys (getFieldNames() + children),
        };
        if (epheremal_type_id) {
            rv.epheremal_type_id = epheremal_type_id;
        }
        # add any free-form info to the return value
        if (info) {
            rv.info = info;
        }
        return rv;
    }

    #! Returns a list of registered data provider type paths
    /**
        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
        @note the fields of a type that refers to itself are listed once: a field whose type is already described on the
        path to it is listed without its own fields (since %DataProvider 3.69); getChild() gives the entries of these
    */
    *list<string> listTypes() {
        *list<string> l;
        if (type) {
            l += path;
        }
        foreach DataProviderTypeEntry entry in ((type_children + children).iterator()) {
            if (*list<string> child_list = entry.listTypes()) {
                l += child_list;
            }
        }
        return l;
    }

    #! Returns a list of registered data provider type paths where each type listed is a "parent" type
    /** "Parent" types are types where children are added with the parent

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    *list<string> listParentTypes() {
        *list<string> l;
        if (type && parent) {
            l += path;
        }
        foreach DataProviderTypeEntry entry in ((type_children + children).iterator()) {
            *list<string> child_list = entry.listParentTypes();
            if (child_list) {
                l += child_list;
            }
        }

        return l;
    }

    #! Returns a list of child entry names, if any
    /** @return a list of child entry names, if any
    */
    *list<string> getChildNames() {
        return keys (getFieldNames() + children);
    }

    #! Returns a hash whose keys are the names of the fields of the type
    /** @param rec_only if @ref True, then only the fields whose types have fields
    */
    private:internal *hash<auto> getFieldNames(*bool rec_only) {
        if (field_table) {
            return field_table.getFieldNames(field_identity, rec_only);
        }
        return rec_only ? rec_children : type_children;
    }

    #! Returns the entry of the given field of the type, if there is one
    /** The entry of a field of a type whose field entries are stored at another place is made here, for the caller
        only, with no ephemeral ID, as the readers of a type cache do not change its entries (qore#10289)
    */
    private *DataProviderTypeEntry getFieldEntry(string field) {
        if (!field_table) {
            return type_children{field};
        }
        if (*hash<DataProviderTypeFieldInfo> f = field_table.getField(field_identity, field)) {
            return new DataProviderTypeEntry(path, field, f, shared, field_table);
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the type at the entry level, if any
    /** @return the type at the entry level, if any
    */
    *AbstractDataProviderType getType() {
        return type;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the type at the entry level, if any, otherwise throws an exception
    /** @return the type at the entry level, if any, otherwise throws an exception

        @throw NO-TYPE this entry has no type, only children
    */
    *AbstractDataProviderType getTypeEx() {
        *AbstractDataProviderType type = getType();
        if (!type) {
            throw "NO-TYPE", sprintf("%y has no type, only children", path);
        }
        return type;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given child, if any
    /** @return the given child, if any

        @note Below a type that refers to itself, the entries of fields can be made when they are asked for: each call
        returns a new object then, which belongs to the caller; a change of it does not reach the type cache
    */
    *DataProviderTypeEntry getChild(string child) {
        return children{child} ?? getFieldEntry(child);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given child, if any, otherwise throws an exception
    /** @return the given child, if any, otherwise throws an exception

        @throw INVALID-CHILD the given child is unknown
    */
    *DataProviderTypeEntry getChildEx(string child) {
        *DataProviderTypeEntry rv = getChild(child);
        if (!rv) {
            throw "INVALID-CHILD", sprintf("%y has no child %y; known children: %y", path, child, keys children);
        }
        return rv;
    }

    #! Checks if the given child can be removed, if it exists
    /** @return @ref True if the child exists and can be removed, @ref False if not
    */
    bool checkRemoveChild(string child) {
        return children{child} && !children{child}.locked;
    }

    #! Checks if the given child can be removed, if it exists
    /** @return @ref True if the child exists and can be removed, @ref False if not

        @throw TYPE-LOCK-ERROR the given child cannot be removed, because it is locked
    */
    bool checkRemoveChildEx(string child) {
        if (children{child}.locked) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is locked and cannot be removed", path, child);
        }
        return children{child} ? True : False;
    }

    #! Removes the given child, if it exists
    /** @return the type entry removed

        @throw TYPE-LOCK-ERROR the given child cannot be removed because it is locked
        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note In a type cache, the child is removed through the cache, under its lock: the types of the child and of
        the entries below it are removed from the cache's size and indexes; the call waits for the lock (see
        setType()) (qore#8950)
    */
    DataProviderTypeEntry removeChild(string child) {
        checkChange(True);
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> change = DataProviderTypeCachePrivate::removeEntryChild(cache, self,
                child);
            if (change.routed) {
                return change.entry;
            }
        }
        return DataProviderTypeEntryPrivate::removeChildChecked(self, child);
    }

    #! Locks all types
    /** @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note In a type cache, the types are locked under the cache's lock, so that no registration or removal in the
        cache runs at the same time; the cache's size and indexes do not change; the call waits for the lock (see
        setType()) (qore#8950)
    */
    lockAll() {
        checkChange();
        if (*DataProviderTypeCache cache = type_cache) {
            if (DataProviderTypeCachePrivate::lockEntryAll(cache, self).routed) {
                return;
            }
        }
        if (type && !locked) {
            locked = True;
        }
        map $1.lockAll(), children.iterator();
    }

    #! Clears the type hierarchy of all non-locked types
    /** @return @ref True if the entry holds nothing afterwards (no type and no children)

        @throw LOCK-ERROR the entry is an entry of a type cache, and the calling thread holds the read lock of the
        cache (see DataProviderTypeCache::getLock())

        @note In a type cache, the types are removed through the cache, under its lock, and also from the cache's size
        and indexes; the call waits for the lock (see setType()) (qore#8950)
    */
    bool clear() {
        checkChange(True);
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> change = DataProviderTypeCachePrivate::clearEntry(cache, self);
            if (change.routed) {
                return change.result;
            }
        }
        if (!locked && type) {
            remove type;
            # the stored type is gone: drop the built-in mark with it, so a type registered later at this path is
            # not seen as built-in until the host marks it again (qore#10127)
            builtin = False;
            setTypeChildren(<Priv::DataProviderTypeEntryChildren>{});
        }
        foreach DataProviderTypeEntry entry in (children.iterator()) {
            if (entry.clear()) {
                remove children{entry.getName()};
            }
        }
        return !type && !children;
    }

    #! Returns the given child and creates it if necessary
    /** @return the given child and creates it if necessary

        @throw LOCK-ERROR the child is created for an entry of a type cache, and the calling thread holds the read lock
        of the cache (see DataProviderTypeCache::getLock())

        @note The child of an entry of a type cache is created under the cache's write lock, so the call waits while
        another thread holds it, and is an entry of the cache only if the entry still is one then (qore#8950)
    */
    DataProviderTypeEntry getCreateChild(string child) {
        if (*DataProviderTypeEntry rv = children{child}) {
            return rv;
        }
        checkChange();
        code change = DataProviderTypeEntry sub () {
            return children{child} ?? (children{child} = newChild(child));
        };
        if (*DataProviderTypeCache cache = type_cache) {
            hash<Priv::TypeCacheEntryChange> rv = DataProviderTypeCachePrivate::changeEntry(cache, self, change);
            if (rv.routed) {
                return rv.value;
            }
        }
        return change();
    }

    #! Makes the copy an entry of its own, which is in no type cache, with copies of the entries below it
    /** The copy has the type, the lock, the ID and the information of the entry; its children and the entries of the
        fields of its type are copies as well, so that a change of the copy does not change the entry or its cache
        (qore#8950); a copy of an entry of the process-wide type cache is not an entry of it, and is not marked as a
        shared object.  An entry of a type cache is copied under the cache's read lock, so that no change of the cache
        runs while the entry and the entries below it are copied, and the call waits while another thread holds the
        write lock

        @throw SHARED-OBJECT-ERROR the entry is an entry of the process-wide type cache, and the calling code is
        restricted or acts for restricted code (Qore::SandboxManager::isRestricted()), or that the library classifies
        as restricted without a restricting sandbox, such as the code of a %Program that restricted code committed code
        into (Qore::SandboxManager::createsSharedObjects() is @ref False); code that a trusted (governed) sandbox
        governs copies it
    */
    copy(DataProviderTypeEntry old) {
        # refused to restricted code, as the library refuses it a copy of a shared object (qore#8245, qore#7667)
        DataProviderTypeEntryPrivate::checkSharedCopy(old.shared, "DataProviderTypeEntry");
        remove type_cache;
        shared = False;
        # the members are read again from the entry under the lock of its cache, as the copy of the members that
        # was made before this method ran was made without it
        code copy_members = sub () {
            copyMembers(old);
        };
        if (*DataProviderTypeCache cache = old.type_cache) {
            if (DataProviderTypeCachePrivate::readEntry(cache, copy_members).routed) {
                return;
            }
        }
        copy_members();
    }

    #! Copies the members of the given entry for copy(), with copies of the entries below it (qore#8950)
    /** The mark of an entry that a rolled-back registration left is kept, so that the copy of a type cache removes
        the entry when it holds nothing, as the cache does (see DataProviderTypeCache::copy()); a copy of a single
        entry is in no cache, where the mark has no effect
    */
    private:internal copyMembers(DataProviderTypeEntry old) {
        type = old.type;
        locked = old.locked;
        parent = old.parent;
        epheremal_type_id = old.epheremal_type_id;
        info = old.info;
        orphan = old.orphan;
        field_table = old.field_table;
        field_identity = old.field_identity;
        children = old.children ? map {$1.key: $1.value.copy()}, old.children.pairIterator() : NOTHING;
        type_children = old.type_children
            ? map {$1.key: $1.value.copy()}, old.type_children.pairIterator()
            : NOTHING;
        rec_children = old.rec_children ? map {$1: type_children{$1}}, keys old.rec_children : NOTHING;
    }

    #! Sets the start of the sequence for epheremal IDs
    /** @param n the new sequence start number, if the number is negative, negative IDs will be assigned

        @throw TYPE-ID-ERROR Cannot set the ID start after IDs have already been assigned
        @throw SANDBOX-REGISTRATION-ERROR code that is restricted or acts for restricted code cannot change the
            sequence, which is process-wide (see @ref sandbox_process_wide_registries)

        @since DataProvider 3.0
    */
    static setEpheremalIdStart(int n) {
        # the sequence is process-wide (qore#6744)
        SandboxManager::checkProcessWideRegistrationOf("change the data provider type ID sequence", NOTHING);
        int c = seq.getCurrent();
        if (c != 1) {
            throw "TYPE-ID-ERROR", sprintf("Cannot set sequence start; %d IDs have already been assigned", c);
        }
        if (n < 0) {
            neg = True;
            n = -n;
        }
        seq = new Sequence(n);
    }

    #! Returns the entries of the attributes of a type, which can be referenced as children
    /** The entry is not changed, so that a failure leaves it as it was (qore#8950); runs no code of a type

        @param identity the identity of the type in \a table
        @param table the fields of the type and of the types that it refers to
        @param stored the identities of the types whose fields have entries, if a type refers to itself: with one place
        for each type, the number of entries does not grow with the number of paths to a type
    */
    private:internal hash<Priv::DataProviderTypeEntryChildren> getTypeChildren(string identity,
            DataProviderTypeFieldTable table, reference<hash<string, bool>> stored) {
        hash<Priv::DataProviderTypeEntryChildren> rv();
        if (table.isCyclic()) {
            stored{identity} = True;
        }
        if (*hash<string, hash<DataProviderTypeFieldInfo>> infos = table.getFields(identity)) {
            # the entries of the fields of the type are marked shared if this entry is (issue #7674)
            foreach hash<auto> i in (infos.pairIterator()) {
                rv.type_children{i.key} = new DataProviderTypeEntry(path, i.key, i.value, shared, table, \stored);
            }
            rv.rec_children = map {$1.key: rv.type_children{$1.key}}, infos.pairIterator(), $1.value.has_fields;
            if (!rv.rec_children) {
                remove rv.rec_children;
            }
        }
        return rv;
    }

    #! Sets up attributes as children
    private:internal setTypeChildren(hash<Priv::DataProviderTypeEntryChildren> tc) {
        type_children = tc.type_children;
        rec_children = tc.rec_children;
        removeFieldTable();
    }

    #! Removes the table that the entries of the fields of the type are made from, if there is one (qore#10289)
    private removeFieldTable() {
        remove field_table;
        remove field_identity;
    }

    #! Creates the entry as the entry of a field of a type
    /** @param path the path of the entry of the type
        @param name the name of the field
        @param field the type of the field
        @param shared if the entry of the type is in the process-wide type cache
        @param table the fields of the types that the registered type refers to
        @param stored the identities of the types whose fields have entries (see getTypeChildren()); if not given, the
        entry is made for a reader of an entry whose field entries are not stored (qore#10289)
    */
    private:internal constructor(string path, string name, hash<DataProviderTypeFieldInfo> field, bool shared,
            DataProviderTypeFieldTable table, *reference<hash<string, bool>> stored) {
        if (path == "/") {
            self.path = "/" + name;
        } else {
            self.path = path + "/" + name;
        }
        self.name = name;
        self.type = field.type;
        if (!exists stored) {
            # not an entry of the cache; sandboxed code cannot change it either, as any other entry of the type
            self.shared = shared;
            field_table = table;
            field_identity = field.identity;
            return;
        }
        if (shared) {
            # the entry of a field of a type of the process-wide cache, which its parent stores once it is created
            # (qore#7674, qore#8245); the type was published with the parent's type
            shareEntry();
        }
        epheremal_type_id = neg ? -seq.next() : seq.next();
        if (!field.has_fields) {
            return;
        }
        if (stored{field.identity}) {
            field_table = table;
            field_identity = field.identity;
            return;
        }
        setTypeChildren(getTypeChildren(field.identity, table, \stored));
    }
}

#! A field of a type in a @ref DataProvider::DataProviderTypeFieldTable "DataProviderTypeFieldTable"
/** @since DataProvider 3.69
*/
public hashdecl DataProviderTypeFieldInfo {
    #! The type of the field
    AbstractDataProviderType type;

    #! The identity of the type in the table
    string identity;

    #! If the type has fields
    bool has_fields;
}

#! The fields of a registered type and of the types that it refers to, by the identity of the type (qore#10289)
/** Filled once, before the entries of the fields are made, and only read later.  If a type refers to itself, directly
    or through other types, the entries of the fields of each type are stored at one place only, and every other field
    with the type gives its fields from here: they are read once, when the type is registered, as code with fewer rights
    than the owner of a hashdecl cannot read them.

    @note This class is used by @ref DataProvider::DataProviderTypeEntry "DataProviderTypeEntry"; it is public so that
    an entry can be deserialized

    @since DataProvider 3.69
*/
public class DataProviderTypeFieldTable inherits Qore::Serializable {
    private:internal {
        #! The identity of the registered type
        string identity;

        #! The fields of each type with fields
        hash<string, hash<string, hash<DataProviderTypeFieldInfo>>> types = {};

        #! If a type refers to itself, directly or through other types
        bool cyclic = False;
    }

    #! Creates an empty table; see @ref make()
    private:internal constructor(string identity) {
        self.identity = identity;
    }

    #! Returns a table with the fields of a type and of every type that it refers to
    /** @param type the type
        @param path the path of the entry of the type
        @param shared if the entry of the type is in the process-wide type cache
    */
    static DataProviderTypeFieldTable make(AbstractDataProviderType type, string path, bool shared) {
        # the type of a hashdecl member is a new object each time that it is read: types are compared by identity
        bool own_identities = Priv::open_type_identities();
        on_exit if (own_identities) {
            remove Priv::type_identities;
        }
        DataProviderTypeFieldTable rv(Priv::get_described_identity(type));
        hash<string, bool> opened = {};
        if (*hash<string, AbstractDataField> fields = type.getFields()) {
            rv.addFields(path == "/" ? "" : path, rv.identity, fields, shared, \opened);
        }
        return rv;
    }

    #! Records the fields of a type and of the types that they refer to, each type once
    /** @param path the path of the entry of the type
        @param id the identity of the type
        @param fields the fields of the type
        @param shared if the entry of the type is in the process-wide type cache
        @param opened the identities of the types on the path to this one
    */
    private:internal addFields(string path, string id, hash<string, AbstractDataField> fields, bool shared,
            reference<hash<string, bool>> opened) {
        # the fields that the type gives are checked before their code runs (their types; qore#6947)
        if (shared) {
            DataProviderSandboxState::checkPublishable("data provider type", path, fields);
        }
        opened{id} = True;
        hash<string, hash<DataProviderTypeFieldInfo>> infos = {};
        foreach hash<auto> i in (fields.pairIterator()) {
            AbstractDataProviderType type = cast<AbstractDataField>(i.value).getType();
            string type_id = Priv::get_described_identity(type);
            *hash<string, AbstractDataField> type_fields = type.getFields();
            infos{i.key} = <DataProviderTypeFieldInfo>{
                "type": type,
                "identity": type_id,
                "has_fields": type_fields.val(),
            };
            if (!type_fields) {
                continue;
            }
            if (opened{type_id}) {
                cyclic = True;
            } else if (!types{type_id}) {
                addFields(path + "/" + i.key, type_id, type_fields, shared, \opened);
            }
        }
        types{id} = infos;
        remove opened{id};
    }

    #! Returns the identity of the registered type
    string getIdentity() {
        return identity;
    }

    #! Returns True if a type refers to itself, directly or through other types
    bool isCyclic() {
        return cyclic;
    }

    #! Returns the types of all fields
    list<AbstractDataProviderType> getTypes() {
        list<AbstractDataProviderType> rv = ();
        foreach hash<string, hash<DataProviderTypeFieldInfo>> fields in (types.iterator()) {
            rv += (map $1.type, fields.iterator());
        }
        return rv;
    }

    #! Returns the fields of a type, if it has any
    *hash<string, hash<DataProviderTypeFieldInfo>> getFields(string id) {
        return types{id};
    }

    #! Returns the given field of a type, if there is one
    *hash<DataProviderTypeFieldInfo> getField(string id, string field) {
        return types{id}{field};
    }

    #! Returns a hash whose keys are the names of the fields of a type
    /** @param id the identity of the type
        @param rec_only if @ref True, then only the fields whose types have fields
    */
    *hash<auto> getFieldNames(string id, *bool rec_only) {
        *hash<auto> rv = types{id};
        if (rec_only) {
            rv = map {$1.key: True}, rv.pairIterator(), $1.value.has_fields;
        }
        return rv ? rv : NOTHING;
    }
}
}

# Private namespace
namespace Priv {
#! The entries of the attributes of a type, which can be referenced as children of its entry
hashdecl DataProviderTypeEntryChildren {
    #! The entries of the attributes
    *hash<string, DataProviderTypeEntry> type_children;

    #! The entries of the attributes that have fields of their own
    *hash<string, DataProviderTypeEntry> rec_children;
}

class DataProviderTypeEntryPrivate inherits DataProviderTypeEntry {
    #! Returns the child entry with the given name, if any; the attributes of the entry's type are not searched
    static *DataProviderTypeEntry getOwnChild(DataProviderTypeEntry entry, string child) {
        return entry.children{child};
    }

    #! Returns the child entries, if any; the attributes of the entry's type are not included (qore#8950)
    static list<DataProviderTypeEntry> getOwnChildren(DataProviderTypeEntry entry) {
        return entry.children ? (map $1, entry.children.iterator()) : ();
    }

    #! Marks or unmarks the entry's type as a built-in type visible to tenant-isolated code (qore#10127)
    /** The mark sits on this registered entry; replacing, removing or registering again at the entry's path loses it
        (a new entry starts unmarked).  A type registered below a marked entry is not marked by that; the host marks
        each built-in type by its own path (see @ref DataProvider::DataProvider::markBuiltinTypes()
        "DataProvider::markBuiltinTypes()").
    */
    static setBuiltin(DataProviderTypeEntry entry, bool builtin = True) {
        entry.builtin = builtin;
    }

    #! Returns True if the type is to be set on the entry, False if the entry already has it (qore#8950)
    /** Calls no method of a type: the refusal names the class of the entry's type and the given name of \a type,
        which the caller read before it resolved the entry and before any code of the type ran

        @throw TYPE-ERROR another type has already been set for this entry
    */
    static bool canSetType(DataProviderTypeEntry entry, AbstractDataProviderType type, string type_name) {
        if (entry.type) {
            if (entry.type != type) {
                throw "TYPE-ERROR", sprintf("%y already contains a type of class %y; cannot set type %y",
                    entry.path, get_class_name(entry.type), type_name);
            }
            return False;
        }
        return True;
    }

    #! Refuses a copy of the process-wide type cache or of one of its entries to restricted code (qore#8245)
    /** The library refuses a copy of a shared object to restricted code only, and lets a class that declares copy()
        make it (qore#7667); the cache and its entries refuse it with the library's classification of restricted code
        before anything is copied, and not to code that a trusted (governed) sandbox governs (qore#8950)

        @throw SHARED-OBJECT-ERROR the copy is refused
    */
    static checkSharedCopy(bool shared, string cls) {
        # the library's classification: createsSharedObjects() is False for restricted code, also for the code of a
        # Program that is restricted for good with no restricting sandbox (qore#7737), which isRestricted(), which
        # looks only at the governing sandboxes, does not see; isRestricted() first, as createsSharedObjects()
        # answers that the code is not restricted when its sandbox cannot be resolved (as in HttpServer)
        if (shared && (SandboxManager::isRestricted() || !SandboxManager::createsSharedObjects())) {
            throw "SHARED-OBJECT-ERROR", sprintf("code that is restricted or acts for restricted code cannot copy an "
                "object of class %y of the process-wide type cache: the object is shared by every Program of the "
                "process", cls);
        }
    }

    #! Raises an exception if the type cannot replace the type of the entry (qore#8950)
    /** Runs no code of the type

        @throw TYPE-LOCK-ERROR type entry cannot be replaced, because it is locked
    */
    static checkReplaceType(DataProviderTypeEntry entry, AbstractDataProviderType type) {
        if (entry.locked && type != entry.type) {
            throw "TYPE-LOCK-ERROR", sprintf("type entry %y cannot be replaced, because it is locked", entry.path);
        }
    }

    #! Stores the type that DataProviderTypeEntry::setType() set on a new entry for the same path (qore#8950)
    /** The entry is checked as by setType(); the type, its lock, its ID and the entries of its fields (created for the
        same path and mark) are copied from the new entry.  Runs no code of a type, also not when it refuses the type
        (see canSetType()), so the type cache stores it with no code running after it resolved the entry.

        @param entry the entry of the cache at the path
        @param prepared the new entry that setType() set the type on
        @param type_name the name of the type, read before the code of the type ran

        @return True if the type was set, False if the entry already has it

        @throw TYPE-ERROR another type has already been set for this entry
    */
    static bool commitType(DataProviderTypeEntry entry, DataProviderTypeEntry prepared, string type_name) {
        if (!canSetType(entry, prepared.type, type_name)) {
            return False;
        }
        copyType(entry, prepared);
        entry.locked = prepared.locked;
        entry.epheremal_type_id = prepared.epheremal_type_id;
        return True;
    }

    #! Stores the type that DataProviderTypeEntry::setOrReplaceType() set on a new entry for the same path (qore#8950)
    /** The entry is checked as by setOrReplaceType(); the type, its information and the entries of its fields are
        copied from the new entry, and its ID if the type is not the one that the entry has.  If \a inherited_id is
        @ref True (the prepared ID was inherited from the entry's pre-check type without a caller-supplied ID) and a
        different type replaced the entry while unlocked, a fresh sequence ID is allocated instead of reusing the
        evicted ID (qore#9071).  Runs no code of the type.

        @return the type that was replaced, if any

        @throw TYPE-LOCK-ERROR type entry cannot be replaced, because it is locked
    */
    static *AbstractDataProviderType commitReplaceType(DataProviderTypeEntry entry, DataProviderTypeEntry prepared,
            bool inherited_id = False) {
        checkReplaceType(entry, prepared.type);
        *AbstractDataProviderType rv = entry.type;
        if (!rv || prepared.type != rv) {
            if (inherited_id && rv) {
                entry.epheremal_type_id = DataProviderTypeEntry::nextTypeId();
            } else {
                entry.epheremal_type_id = prepared.epheremal_type_id;
            }
        }
        copyType(entry, prepared);
        entry.info = prepared.info;
        return rv;
    }

    #! Allocates a fresh ephemeral type ID on \a entry (qore#9071)
    static renewTypeId(DataProviderTypeEntry entry) {
        entry.epheremal_type_id = DataProviderTypeEntry::nextTypeId();
    }

    #! Copies the type and the entries of its fields from a new entry for the same path (qore#8950)
    private static copyType(DataProviderTypeEntry entry, DataProviderTypeEntry prepared) {
        entry.type = prepared.type;
        # the built-in mark belongs to the type that is stored: a type copied over this path carries the prepared
        # entry's mark (a freshly prepared entry is not built-in) and never the mark of the type it replaced, so a
        # mark cannot outlive the type it was set on (qore#10127)
        entry.builtin = prepared.builtin;
        entry.parent = True;
        entry.type_children = prepared.type_children;
        entry.rec_children = prepared.rec_children;
        # a prepared entry stores the entries of the fields of its type
        entry.removeFieldTable();
    }

    #! Removes the type of the entry, with what goes with it, so that it is an entry without a type (qore#8961)
    static clearType(DataProviderTypeEntry entry) {
        removeType(entry);
        entry.locked = False;
        entry.parent = False;
        remove entry.epheremal_type_id;
        remove entry.info;
    }

    #! Removes the given child entry, if the entry has it as its child; returns True if it was removed (qore#8961)
    /** The child and the entries below it are no longer entries of the entry's type cache (qore#8950)
    */
    static bool removeOwnChild(DataProviderTypeEntry entry, DataProviderTypeEntry child) {
        string name = child.getName();
        if (entry.children{name} != child) {
            return False;
        }
        remove entry.children{name};
        if (!entry.children) {
            remove entry.children;
        }
        unlink(child);
        return True;
    }

    #! Removes the given child as DataProviderTypeEntry::removeChild() does, with its checks (qore#8950)
    /** Runs no code of a type

        @throw TYPE-LOCK-ERROR the given child cannot be removed because it is locked or is an attribute of the type
    */
    static *DataProviderTypeEntry removeChildChecked(DataProviderTypeEntry entry, string child) {
        if (entry.children{child}.locked) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is locked and cannot be removed", entry.path, child);
        }
        if (!entry.children{child} && entry.getFieldEntry(child)) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is an attribute of the type and cannot be removed", entry.path,
                child);
        }
        return remove entry.children{child};
    }

    #! Locks the types of the entry and of the entries below it, as DataProviderTypeEntry::lockAll() does (qore#8950)
    static lockSubtree(DataProviderTypeEntry entry) {
        if (entry.type && !entry.locked) {
            entry.locked = True;
        }
        map lockSubtree($1), entry.children.iterator();
    }

    #! Removes the type of the entry as DataProviderTypeEntry::clear() does (qore#8950)
    static removeType(DataProviderTypeEntry entry) {
        remove entry.type;
        # the stored type is removed: drop the built-in mark with it, so a type set later at this path is not seen
        # as built-in until the host marks it again, and a mark never outlives the type it was set on (qore#10127)
        entry.builtin = False;
        remove entry.type_children;
        remove entry.rec_children;
        entry.removeFieldTable();
    }

    #! Removes the given child entry of the entry, as DataProviderTypeEntry::removeChild() does (qore#8950)
    /** The child and the entries below it are no longer entries of the entry's type cache
    */
    static detachChild(DataProviderTypeEntry entry, DataProviderTypeEntry child) {
        remove entry.children{child.getName()};
        unlink(child);
    }

    #! Returns the type cache that the entry is attached to, if any (qore#8950)
    static *DataProviderTypeCache getCache(DataProviderTypeEntry entry) {
        return entry.type_cache;
    }

    #! Attaches the entry and the entries below it to the given type cache, with a weak reference (qore#8950)
    /** The attributes of a type (its fields) are not entries that the cache indexes, and stay unattached
    */
    static link(DataProviderTypeEntry entry, DataProviderTypeCache cache) {
        entry.type_cache := cache;
        map link($1, cache), entry.children.iterator();
    }

    #! Detaches the entry and the entries below it from their type cache (qore#8950)
    static unlink(DataProviderTypeEntry entry) {
        remove entry.type_cache;
        map unlink($1), entry.children.iterator();
    }

    #! Detaches the entries of the given type cache, from the given entry down, when the cache is destroyed (qore#8950)
    /** An entry of another cache and the entries below it stay attached: the root of a copy of a cache whose copy()
        failed before it copied the entries is the root of the cache that it copies (see DataProviderTypeCache::copy())
    */
    static unlinkFrom(DataProviderTypeEntry entry, DataProviderTypeCache cache) {
        if (entry.type_cache != cache) {
            return;
        }
        remove entry.type_cache;
        map unlinkFrom($1, cache), entry.children.iterator();
    }

    #! Attaches a child entry that was created detached, once the registration that created it was accepted
    /** The child is an entry with the given parent's path as its path's prefix, and the parent has no child with its
        name (qore#8950): the type cache resolves the parent after the code of the type ran, and runs no code between
        that and this call
    */
    static attachChild(DataProviderTypeEntry entry, DataProviderTypeEntry child) {
        string name = child.getName();
        # the cache's write lock is held, and the child was created for this parent with no code running since
        if (entry.children{name}) {
            throw "TYPE-CACHE-ERROR", sprintf("%y already has a child %y", entry.getPath(), name);
        }
        entry.children{name} = child;
    }

    #! Returns True if the entry is left by a registration that was rolled back (qore#8961)
    static bool isOrphan(DataProviderTypeEntry entry) {
        return entry.orphan;
    }

    #! Sets or clears the mark of an entry that is left by a registration that was rolled back (qore#8961)
    static setOrphan(DataProviderTypeEntry entry, bool orphan) {
        entry.orphan = orphan;
    }
}
}
