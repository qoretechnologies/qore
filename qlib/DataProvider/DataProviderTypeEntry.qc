# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderTypeEntry.qc data provider type entry

/** DataProviderTypeEntry.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

        #! Epheremal ID for the type
        *int epheremal_type_id;

        #! Free-form information related to the type
        *hash<auto> info;

        #! If epheremal IDs should be negative
        static bool neg;
    }

    private:internal {
        #! Sequence for epheremal IDs for types
        static Sequence seq(1);

        #! True if the entry is in the process-wide type cache, whose entries sandboxed code cannot change (qore#6744)
        transient bool shared = False;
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
        # shareObject() only sets the mark, so marking an entry again changes nothing; the class declares no copy()
        # method, as a copy of a shared entry is refused to restricted code (qore#8245)
        if (SandboxManager::createsSharedObjects()) {
            SandboxManager::shareObject(self);
        }
    }

    #! Publishes a type that trusted code places in the process-wide cache (qore#7728, qore#8245)
    /** Every caller of the cache gets the type: it is frozen (see AbstractDataProviderType::freeze()) and published
        (DataProviderSandboxState::publish()), which marks it, and every type and field that it reaches, as shared
        objects, so that restricted code that gets it from the cache cannot change, delete, copy or serialize it; the
        code that registered it still can.  It is published before the entry stores it, so that a publication that
        fails stores nothing
    */
    private:internal freezeShared(AbstractDataProviderType type) {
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
            # every caller of the cache gets the type: it is registered and frozen with every type and field that it
            # reaches (qore#7882, qore#8245)
            DataProviderSandboxState::publish("data provider type", path, type, DataProviderSandboxState::TypeClasses);
        }
    }

    #! Returns a new child entry, marked shared if this entry is
    private:internal DataProviderTypeEntry newChild(string child) {
        DataProviderTypeEntry rv(path, child);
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

        @note Locking is a one-way operation
    */
    bool lock() {
        checkChange();
        if (!type) {
            throw "TYPE-LOCK-ERROR", sprintf("type entry %y cannot be locked, because it does not have a type", path);
        }

        bool rv = locked;
        locked = True;
        return rv;
    }

    #! Adds a child node to the entry
    /** @param child the name of the child node to add

        @throw CHILD-ERROR a child with the same name already exists
    */
    addChild(string child) {
        checkChange();
        if (children{child}) {
            throw "CHILD-ERROR", sprintf("%y already contains a child named %y", path, child);
        }
        children{child} = newChild(child);
    }

    #! Sets the type for the entry
    /** @param type the type to set for this entry
        @param locked if the data type should be locked, prohibiting updates and deletions

        @return True if a new type was added, False if not

        @throw TYPE-ERROR a type has already been set for this entry
    */
    bool setType(AbstractDataProviderType type, bool locked = False) {
        checkChange();
        if (self.type) {
            if (self.type != type) {
                throw "TYPE-ERROR", sprintf("%y already contains a type named %y; cannot set type %y", path,
                    self.type.getName(), type.getName());
            }
            return False;
        }

        freezeShared(type);
        self.type = type;
        self.locked = locked;
        epheremal_type_id = neg ? -seq.next() : seq.next();
        parent = True;
        setTypeChildren();
        return True;
    }

    #! Sets or replaces the type for the entry
    /** @param type the type to set for this entry
        @param id optional epheremal type ID
        @param info optional additional free-form information related to the type

        @return True if a new type was added, False if not

        @throw TYPE-LOCK-ERROR type entry cannot be replaced, because it is locked
    */
    *AbstractDataProviderType setOrReplaceType(AbstractDataProviderType type, *int id, *hash<auto> info) {
        checkChange();
        if (locked && type != self.type) {
            throw "TYPE-LOCK-ERROR", sprintf("type entry %y cannot be replaced, because it is locked", path);
        }
        *AbstractDataProviderType rv = self.type;
        freezeShared(type);
        if (info && shared) {
            # every caller of the cache gets the information too: published before it is stored (qore#8245)
            DataProviderSandboxState::publish("data provider type information", path, info,
                DataProviderSandboxState::TypeClasses);
        }
        self.type = type;
        if (!rv || type != rv) {
            epheremal_type_id = id ?? (neg ? -seq.next() : seq.next());
        }
        parent = True;
        self.info = info;
        setTypeChildren();
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns information about this entry
    /** @param rec_children_only if @ref True, then only children with fields are returned

        @return information about this entry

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
            "children": rec_children_only
                ? keys (rec_children + children)
                : keys (type_children + children),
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
        return keys (type_children + children);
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
    */
    *DataProviderTypeEntry getChild(string child) {
        return children{child} ?? type_children{child};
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
    */
    DataProviderTypeEntry removeChild(string child) {
        checkChange(True);
        if (children{child}.locked) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is locked and cannot be removed", path, child);
        }
        if (!children{child} && type_children{child}) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is an attribute of the type and cannot be removed", path, child);
        }
        return remove children{child};
    }

    #! Locks all types
    lockAll() {
        checkChange();
        if (type && !locked) {
            locked = True;
        }
        map $1.lockAll(), children.iterator();
    }

    #! Clears the type hierarchy of all non-locked types
    bool clear() {
        checkChange(True);
        if (!locked && type) {
            remove type;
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
    */
    DataProviderTypeEntry getCreateChild(string child) {
        if (*DataProviderTypeEntry rv = children{child}) {
            return rv;
        }
        checkChange();
        return children{child} = newChild(child);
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

    #! Sets up attributes as children
    private:internal setTypeChildren() {
        *hash<string, AbstractDataField> fields = type.getFields();
        if (fields) {
            # the entries of the fields of the type are marked shared if this entry is (issue #7674)
            type_children = map {$1.key: new DataProviderTypeEntry(path, $1.key, $1.value.getType(), shared)},
                fields.pairIterator();
            rec_children = map {$1.key: $1.value}, type_children.pairIterator(), $1.value.getType().getFields();
            if (!rec_children) {
                remove rec_children;
            }
        } else {
            remove type_children;
            remove rec_children;
        }
    }

    #! Creates the entry as a child node
    /**
    */
    private:internal constructor(string path, string name, AbstractDataProviderType type, bool shared) {
        if (path == "/") {
            self.path = "/" + name;
        } else {
            self.path = path + "/" + name;
        }
        self.name = name;
        self.type = type;
        if (shared) {
            # the entry of a field of a type of the process-wide cache, which its parent stores once it is created
            # (qore#7674, qore#8245); the type was published with the parent's type
            shareEntry();
        }
        epheremal_type_id = neg ? -seq.next() : seq.next();
        setTypeChildren();
    }
}
}

# Private namespace
namespace Priv {
class DataProviderTypeEntryPrivate inherits DataProviderTypeEntry {
    #! Removes the given child unconditionally, even if locked
    static forceRemoveChild(DataProviderTypeEntry entry, string child) {
        remove entry.children{child};
        remove entry.type_children{child};
        remove entry.rec_children{child};
    }
}
}
