# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderTypeCache.qc module for data access and introspection

/* DataProviderTypeCache.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

# Private namespace
namespace Priv {
#! The entries of a path of the type cache that a registration needs (qore#8950)
hashdecl TypeCachePathEntries {
    #! The entry for the path
    DataProviderTypeEntry entry;

    #! The entry of the cache that the first entry that the cache does not have is attached to, if any
    *DataProviderTypeEntry parent;

    #! The first entry of the path that the cache does not have, if any; created detached
    *DataProviderTypeEntry first;

    #! The entries that the registration creates, from \c first to \c entry, if any (qore#8961)
    *list<DataProviderTypeEntry> created;
}

#! The result of a change of an entry that its type cache makes for it (qore#8950)
hashdecl TypeCacheEntryChange {
    #! True if the cache made the change; False if the entry is not attached to it, and is changed alone
    bool routed = False;

    #! The result of DataProviderTypeEntry::setType() or DataProviderTypeEntry::clear()
    bool result = False;

    #! The type that DataProviderTypeEntry::setOrReplaceType() replaced, if any
    *AbstractDataProviderType old_type;

    #! The entry that DataProviderTypeEntry::removeChild() removed, if any
    *DataProviderTypeEntry entry;

    #! The value of the change of DataProviderTypeEntry::lock() or DataProviderTypeEntry::getCreateChild()
    auto value;
}
}

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Data provider type cache class
public class DataProviderTypeCache inherits Qore::Serializable {
    private {
        #! Data provider data type cache
        DataProviderTypeEntry root();

        #! Data provider type cache lock
        transient RWLock rwlock();

        #! Map of epheremal type IDs to types
        hash<string, DataProviderTypeEntry> tmap;

        #! Map of path names to types
        hash<string, DataProviderTypeEntry> trmap;

        #! The size of the cache
        int size = 0;
    }

    private:internal {
        #! True if this is the process-wide cache of the DataProvider module, which sandboxed code cannot change
        bool shared;
    }

    #! Creates the cache
    /** @param shared @ref True for the process-wide cache of the module, which sandboxed code cannot change
        (qore#6747)
    */
    constructor(*bool shared) {
        self.shared = shared ?? False;
        # the entries of the cache are changed through it, so that it indexes their types (qore#8950)
        DataProviderTypeEntryPrivate::link(root, self);
        if (self.shared) {
            # the entries, which DataProvider::getTypeRoot() gives to any caller, refuse changes by sandboxed code
            # (qore#6744)
            root.markShared();
            # DataProvider::getTypeCache() gives the cache to any caller: trusted code marks it as a shared object, so
            # that restricted code cannot change, delete, copy or serialize it (qore#8245); the mark vouches for nothing
            # that the cache holds, which is checked when it is stored, so it is not recorded as checked (qore#8992)
            if (SandboxManager::createsSharedObjects()) {
                SandboxManager::shareObject(self, False);
            }
        }
    }

    #! Destroys the cache
    /** Its entries that code still holds are detached from it, and are changed alone since (qore#8950)
    */
    destructor() {
        DataProviderTypeEntryPrivate::unlinkFrom(root, self);
    }

    #! Makes the copy a cache of its own, with copies of the entries, attached to it, its own indexes and its own lock
    /** A change made through the copy or its entries does not change the cache, and the reverse (qore#8950); a copy
        of the process-wide cache is a cache of its own, which is not shared.  The entries are copied under the
        cache's read lock (see DataProviderTypeEntry::copy()), and the entries that a rolled-back registration left
        are removed from the copy once they hold nothing, as from the cache

        @throw SHARED-OBJECT-ERROR the cache is the process-wide cache (DataProvider::getTypeCache()), and the calling
        code is restricted or acts for restricted code, also the code of a %Program that is restricted for good
        (see DataProviderTypeEntry::copy()); code that a trusted (governed) sandbox governs copies it
    */
    copy(DataProviderTypeCache old) {
        # refused to restricted code, as the library refuses it a copy of a shared object (qore#8245, qore#7667)
        DataProviderTypeEntryPrivate::checkSharedCopy(old.shared, "DataProviderTypeCache");
        rwlock = new RWLock();
        shared = False;
        # the root, which is attached to the cache, is copied under the cache's read lock
        root = old.root.copy();
        size = 0;
        tmap = new hash<string, DataProviderTypeEntry>();
        trmap = new hash<string, DataProviderTypeEntry>();
        indexTree(root);
        DataProviderTypeEntryPrivate::link(root, self);
    }

    #! Indexes the types of the given entry and of the entries below it, for a copy of a cache (qore#8950)
    private:internal indexTree(DataProviderTypeEntry entry) {
        if (entry.hasType()) {
            ++size;
            trmap{entry.getPath()} = entry;
            if (exists (*int id = entry.getEpheremalTypeId())) {
                tmap{id} = entry;
            }
        }
        map indexTree($1), DataProviderTypeEntryPrivate::getOwnChildren(entry);
    }

    #! Restores the deserialized members of the cache, whose entries are attached to it (qore#8950)
    private:internal deserializeMembers(*hash<auto> members) {
        self += members;
        rwlock = new RWLock();
        DataProviderTypeEntryPrivate::link(root, self);
    }

    #! Refuses a change of the process-wide cache to sandboxed code (qore#6747)
    private:internal checkChange(string path, *bool removal) {
        if (shared) {
            # Kept on caller-only check for qore#6948 part 1; value-aware check moves in qore#6948 part 2
            # after external trusted-thread callers migrate to building detached type values.
            DataProviderSandboxState::checkSharedRegistration("data provider type cache", "data provider type", path,
                removal);
        }
    }

    #! Register a new data provider type in the cache
    /** @param path a \c "/" separated path for the type; this is the lookup index
        @param type the new data provider type
        @param locked if the data type should be locked, prohibiting updates and deletions
        @param set_rollback set rollback code; for use in module registration: if the initialization of the module
        fails, the registration is undone, also the entries of the path that it created (see
        @ref DataProvider::ImplicitModuleTransaction "ImplicitModuleTransaction")

        @throw PROVIDER-ERROR the given provider has already been registered
        @throw TYPE-ARG-ERROR the type is already registered under a different path

        @note
        - types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)
        - the registration is atomic: one that is refused or fails leaves the cache as it was, with no entries of the
          path that it created and no entry changed, so that a later lookup of the path, a type loader for it and a
          later registration at it are not affected (qore#8950)
        - the code of the type that the registration runs (AbstractDataProviderType::getName(),
          AbstractDataProviderType::getFields() and, in the process-wide cache, AbstractDataProviderType::freeze())
          runs outside the cache's lock unless the calling thread already holds the write lock (see getLock()), so
          concurrent cache operations are not blocked and the type's code can call back into the cache on the same
          thread or on another thread without deadlocking; the path is resolved and committed atomically under the
          write lock afterwards, so any concurrent or re-entrant registration takes effect as if it had run first
          (qore#8950, qore#9071)
    */
    registerType(string path, AbstractDataProviderType type, bool locked = False, *bool set_rollback) {
        checkChange(path);
        # a type that the caller may not publish is refused before any of its code runs, such as getPath() below
        # (qore#6947)
        checkSharedCandidate(path, type, NOTHING);
        list<string> type_path = DataProvider::getPathList(\path);

        # a failure clears only the path that this call set, not the path of a type that is registered at it
        # (qore#8950, qore#9071)
        bool path_set = setTypePath(type, path);
        on_error if (path_set) {
            clearTypePathOnError(type, type_path);
        }

        # refuse a thread that holds the read lock before running any code of the type (qore#8950, qore#9071)
        if (rwlock.readLockOwner()) {
            rwlock.writeLock();
        }
        bool needs_lock = !rwlock.writeLockOwner();

        # the name of the type is read outside the lock (unless the caller holds it), for a refusal by the entry that
        # the cache has at the path, which calls no method of a type (qore#8950, qore#9071)
        string type_name = type.getName();
        # an entry that has a type refuses another one, and has nothing to do for the same one, before any code runs
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            if ((*DataProviderTypeEntry entry = getPathEntry(type_path))
                && !DataProviderTypeEntryPrivate::canSetType(entry, type, type_name)) {
                return;
            }
        }

        # the code of the type (getFields(), and freeze() in the process-wide cache) runs once, in setType() on a new
        # detached entry that no other code can reach, outside the cache's lock (unless the caller holds it), so it
        # cannot stall other threads or deadlock if it accesses the cache on another thread (qore#8950, qore#9071);
        # the path is resolved and committed under the write lock after it runs, with no code running until the type
        # is stored
        DataProviderTypeEntry leaf = newPathEntry(type_path);
        leaf.setType(type, locked);

        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }

        # the entry and the indexes are changed as a whole: a stop of the thread is raised after it, and no code of the
        # type runs in it
        defer_thread_cancel(sub () {
            hash<Priv::TypeCachePathEntries> attached = attachPathEntry(type_path, leaf);
            DataProviderTypeEntry type_entry = attached.entry;
            # the entries that this registration created (qore#8961)
            *list<DataProviderTypeEntry> created;
            bool added;
            if (type_entry == leaf) {
                added = True;
                created = attached.created;
            } else {
                # the cache has an entry at the path: it gets the type, checked again, as the code of the type can have
                # set one on it; a refused type stays frozen and published by setType(), which is harmless: only
                # trusted code stores types in the process-wide cache, the type is not in the cache, and its code can
                # still change it (see DataProviderTypeEntry::freezeShared())
                added = DataProviderTypeEntryPrivate::commitType(type_entry, leaf, type_name);
            }
            if (added) {
                # the entries that rolled-back registrations left, which this registration now uses (qore#8961)
                *list<DataProviderTypeEntry> orphans = indexAdded(type_entry, type_path);

                if (set_rollback) {
                    # the registration is undone if module initialization fails: the type and the entries that it
                    # created or took over (qore#8961); a registration of a type that the entry already had added
                    # nothing
                    list<DataProviderTypeEntry> owned = ();
                    if (orphans) {
                        owned += orphans;
                    }
                    if (created) {
                        owned += created;
                    }
                    ImplicitModuleTransaction::add(sub () {
                        rollbackRegistration(type_entry, type, owned);
                    });
                }
            }
        });
    }

    #! Register or replaces a data provider type in the cache
    /** @param path a \c "/" separated path for the type; this is the lookup index
        @param type the new data provider type
        @param id optional epheremal type ID
        @param info optional additional free-form information related to the type

        @return True if the type was replaced or added

        @throw TYPE-LOCK-ERROR type entry cannot be replaced, because it is locked
        @throw TYPE-ARG-ERROR the type is already registered under a different path

        @note
        - types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)
        - the registration is atomic: one that is refused or fails leaves the cache as it was, with no entries of the
          path that it created and the type, ID and information of an existing entry unchanged (qore#8950)
        - the code of the type that the registration runs runs outside the cache's lock (unless the caller holds it)
          and can access or update the cache on the same thread or on another thread, as with registerType()
          (qore#9071)
    */
    bool registerOrReplaceType(string path, AbstractDataProviderType type, *int id, *hash<auto> info) {
        checkChange(path);
        # a type that the caller may not publish is refused before any of its code runs, such as getPath() below
        # (qore#6947)
        checkSharedCandidate(path, type, info);
        list<string> type_path = DataProvider::getPathList(\path);

        # a failure clears only the path that this call set, not the path of a type that is registered at it
        # (qore#8950, qore#9071)
        bool path_set = setTypePath(type, path);
        on_error if (path_set) {
            clearTypePathOnError(type, type_path);
        }

        # refuse a thread that holds the read lock before running any code of the type (qore#8950, qore#9071)
        if (rwlock.readLockOwner()) {
            rwlock.writeLock();
        }
        bool needs_lock = !rwlock.writeLockOwner();

        # as in registerType(): pre-check under a brief read lock, then run the code of the type once in
        # setOrReplaceType() on a new detached entry outside the lock (unless the caller holds it), and resolve and
        # commit the path under the write lock afterwards (qore#8950, qore#9071)
        *int leaf_id = id;
        bool inherited_id = False;
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            if (*DataProviderTypeEntry entry = getPathEntry(type_path)) {
                # a locked entry refuses another type before any code runs
                DataProviderTypeEntryPrivate::checkReplaceType(entry, type);
                # the same type keeps its ID: none is taken from the sequence for it
                if (entry.getType() == type) {
                    leaf_id = entry.getEpheremalTypeId();
                    inherited_id = !exists id;
                }
            }
        }
        DataProviderTypeEntry leaf = newPathEntry(type_path);
        leaf.setOrReplaceType(type, leaf_id, info);

        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }

        *AbstractDataProviderType old_type;
        # the entry and the indexes are changed as a whole: a stop of the thread is raised after it, and no code of the
        # type runs in it
        defer_thread_cancel(sub () {
            DataProviderTypeEntry type_entry = attachPathEntry(type_path, leaf).entry;
            # the ID of the type that is replaced, if any
            *int old_id;
            if (type_entry != leaf) {
                old_id = type_entry.getEpheremalTypeId();
                # the cache has an entry at the path: it gets the type, checked again, as in registerType()
                old_type = DataProviderTypeEntryPrivate::commitReplaceType(type_entry, leaf, inherited_id);
            } else if (inherited_id && exists tmap{leaf.getEpheremalTypeId()}) {
                # if the inherited ID is already bound to another entry after the unlocked window, allocate a fresh ID
                DataProviderTypeEntryPrivate::renewTypeId(leaf);
            }
            indexReplaced(type_entry, type, old_type, old_id, type_path);
        });
        return old_type != type;
    }

    #! Marks the type registered at the given path as a built-in type visible to tenant-isolated code (qore#10127)
    /** Built-in types are the types that every tenant-isolated caller sees (see
        @ref DataProvider::DataProvider::markBuiltinTypes() "DataProvider::markBuiltinTypes()").  The mark sits on the
        registered entry: replacing, removing or registering a type again at the path loses it.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is sandboxed or acts for sandboxed code; a built-in
        mark changes what every tenant sees, so it is refused as any change to the process-wide cache is (qore#10127)
        @throw PROVIDER-ERROR no data provider type is registered at the path
    */
    markBuiltin(string path) {
        # a built-in mark changes what every tenant-isolated caller sees: sandboxed code, and code that acts for it,
        # is refused, as for any change to the process-wide cache (qore#10127)
        checkChange(path);
        # take the write lock re-entrantly: a type-registering module marks its types from its top-level code, which
        # runs while the module-load transaction already holds the write lock, so an unconditional grab would raise
        # LOCK-ERROR ("grab the write lock twice"); this follows the cache's own locking discipline (qore#10127)
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        # the mark is made on the entry resolved under the write lock, so a concurrent replacement of the entry at the
        # path does not race with it (qore#10127)
        *DataProviderTypeEntry entry = lookupTypeEntryFromPath(path);
        if (!exists entry || !entry.hasType()) {
            throw "PROVIDER-ERROR", sprintf("cannot mark %y as a built-in data provider type: no type is registered "
                "at that path", path);
        }
        DataProviderTypeEntryPrivate::setBuiltin(entry, True);
        # the tenant type view forwards a read of a built-in type to this process-wide cache and hands out its own type
        # object, not a copy; freeze it here, once, when the host marks it, so tenant-isolated callers that reach it
        # cannot change it.  The process-wide cache freezes a type when it is registered (see
        # DataProviderTypeEntry::freezeShared()), so this is an idempotent guarantee made where the built-in mark is
        # set, not a per-read cost (qore#10127)
        *AbstractDataProviderType type = entry.getType();
        if (type) {
            type.freeze();
        }
    }

    #! Indexes the type that was set on an entry of the cache, which had no type (qore#8950)
    /** The cache's write lock must be held, with no code running since the entry was resolved

        @return the entries of the path that rolled-back registrations left, which the type's entry now uses
        (qore#8961)
    */
    private:internal *list<DataProviderTypeEntry> indexAdded(DataProviderTypeEntry entry, list<string> type_path) {
        ++size;
        tmap{entry.getEpheremalTypeId()} = trmap{entry.getPath()} = entry;
        # the entries that rolled-back registrations left are used by this registration (qore#8961); resolved only
        # now, as the code of the type can have rolled back or made registrations (qore#8950)
        *list<DataProviderTypeEntry> orphans = getPathOrphans(type_path);
        adoptOrphans(orphans);
        return orphans;
    }

    #! Indexes the type that was set on an entry of the cache, or that replaced its type (qore#8950)
    /** The cache's write lock must be held, with no code running since the entry was resolved

        @param entry the entry of the cache
        @param type the type that the entry has now
        @param old_type the type that the entry had, if any
        @param old_id the ID of the type that the entry had, if any
        @param type_path the path of the entry
    */
    private:internal indexReplaced(DataProviderTypeEntry entry, AbstractDataProviderType type,
            *AbstractDataProviderType old_type, *int old_id, list<string> type_path) {
        if (!old_type) {
            indexAdded(entry, type_path);
            return;
        }
        if (old_type == type) {
            return;
        }
        # a replaced entry loses any built-in mark; the host re-marks a built-in type after replacing it, so the
        # type reads do not show tenant-isolated code a type that the host forgets to mark again (qore#10127)
        DataProviderTypeEntryPrivate::setBuiltin(entry, False);
        # the ID of the replaced type no longer finds the entry, which has another type
        if (exists old_id && old_id != entry.getEpheremalTypeId() && tmap{old_id} == entry) {
            remove tmap{old_id};
        }
        tmap{entry.getEpheremalTypeId()} = trmap{entry.getPath()} = entry;
        adoptOrphans(getPathOrphans(type_path));
    }

    #! Checks a type, and the information stored with it, that the process-wide cache would store, before the cache
    #! runs any of the type's code (its path, name and fields; qore#6947)
    /** The check walks the value as its publication does, and marks nothing: a value that the caller may not publish
        is refused with \c DATA-PROVIDER-REGISTRATION-DENIED as its publication would refuse it
        (DataProviderSandboxState::checkPublishable()); the publication checks the value again when it is stored
    */
    private:internal checkSharedCandidate(string path, AbstractDataProviderType type, *hash<auto> info) {
        if (shared) {
            DataProviderSandboxState::checkPublishable("data provider type", path, type);
            if (info) {
                DataProviderSandboxState::checkPublishable("data provider type information", path, info);
            }
        }
    }

    #! Sets the path of a type that is set on an entry of the cache, as registerType() does (qore#8950)
    /** @return @ref True if the path was set, so that a failure clears it

        @throw TYPE-ARG-ERROR the type has another path: it is registered at another path
    */
    private:internal bool setTypePath(AbstractDataProviderType type, string path) {
        if ((*string p = type.getPath()).val()) {
            if (p != path) {
                throw "TYPE-ARG-ERROR", sprintf("Cannot register type %y with new path %y", p, path);
            }
            return False;
        }
        type.setPath(path);
        return True;
    }

    #! Clears the path that this call set on \a type only if \a type is not currently registered at \a type_path
    #! (qore#9071)
    private:internal clearTypePathOnError(AbstractDataProviderType type, list<string> type_path) {
        bool should_clear = False;
        defer_thread_cancel(sub () {
            bool needs_lock = !rwlock.lockOwner();
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            *DataProviderTypeEntry entry = getPathEntry(type_path);
            should_clear = !entry || entry.getType() != type;
        });
        if (should_clear) {
            type.clearPath();
        }
    }

    #! Clears the path that this call set on \a type only if \a type is not currently registered on \a entry (qore#9071)
    private:internal clearEntryTypePathOnError(DataProviderTypeEntry entry, AbstractDataProviderType type) {
        bool should_clear = False;
        defer_thread_cancel(sub () {
            bool needs_lock = !rwlock.lockOwner();
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            should_clear = !isAttached(entry) || entry.getType() != type;
        });
        if (should_clear) {
            type.clearPath();
        }
    }

    #! Returns True if the given entry is an entry of this cache (qore#8950)
    /** The cache's write lock must be held
    */
    private:internal bool isAttached(DataProviderTypeEntry entry) {
        return DataProviderTypeEntryPrivate::getCache(entry) == self;
    }

    #! Takes the cache's write lock, if the calling thread does not hold it, and returns True if it took it
    private:internal bool writeLockIntern() {
        if (rwlock.writeLockOwner()) {
            return False;
        }
        rwlock.writeLock();
        return True;
    }

    #! Sets the type of an entry of the cache for DataProviderTypeEntry::setType() (qore#8950, qore#9071)
    /** As registerType() does for the path of the entry: the code of the type runs once, on a new detached entry for
        its path, outside the cache's lock (unless the caller holds it), and the entry gets the type under the write
        lock afterwards, checked again, with no code running until it is indexed; an entry that the code of the type
        or another thread detached from the cache gets the type alone

        @param entry cache entry that receives the new type
        @param type type to assign to the entry
        @param locked whether to protect the resulting entry from updates and deletion
        @param entered set to @ref True first, so that the caller can tell a call that the cache refused because it
        is being destroyed
    */
    private:internal hash<Priv::TypeCacheEntryChange> setEntryTypeIntern(reference<bool> entered,
            DataProviderTypeEntry entry, AbstractDataProviderType type, bool locked) {
        entered = True;
        # refuse a thread that holds the read lock before running any code of the type (qore#8950, qore#9071)
        if (rwlock.readLockOwner()) {
            rwlock.writeLock();
        }
        bool needs_lock = !rwlock.writeLockOwner();
        string path;
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            # an entry detached since the caller read its cache is changed alone
            if (!isAttached(entry)) {
                return <Priv::TypeCacheEntryChange>{};
            }
            path = entry.getPath();
        }
        # a type that the caller may not publish is refused before any of its code runs, such as getPath() in
        # setTypePath() below, outside the cache's lock as in registerType() (qore#6947); an entry detached above is
        # checked by DataProviderTypeEntry itself
        checkSharedCandidate(path, type, NOTHING);
        # the type has the path of its entry, as with registerType(); runs outside the lock unless the caller holds it
        bool path_set = setTypePath(type, path);
        on_error if (path_set) {
            clearEntryTypePathOnError(entry, type);
        }
        # read outside the lock, as in registerType()
        string type_name = type.getName();
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            if (!isAttached(entry)) {
                if (path_set) {
                    clearEntryTypePathOnError(entry, type);
                }
                return <Priv::TypeCacheEntryChange>{};
            }
            if (!DataProviderTypeEntryPrivate::canSetType(entry, type, type_name)) {
                return <Priv::TypeCacheEntryChange>{"routed": True};
            }
        }
        list<string> type_path = DataProvider::getPathList(\path);
        DataProviderTypeEntry leaf = newPathEntry(type_path);
        leaf.setType(type, locked);

        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        bool added = DataProviderTypeEntryPrivate::commitType(entry, leaf, type_name);
        if (added && isAttached(entry)) {
            indexAdded(entry, type_path);
        }
        return <Priv::TypeCacheEntryChange>{
            "routed": True,
            "result": added,
        };
    }

    #! Sets or replaces the type of an entry of the cache for DataProviderTypeEntry::setOrReplaceType() (qore#8950, qore#9071)
    /** As registerOrReplaceType() does for the path of the entry; see setEntryTypeIntern()
    */
    private:internal hash<Priv::TypeCacheEntryChange> setOrReplaceEntryTypeIntern(reference<bool> entered,
            DataProviderTypeEntry entry, AbstractDataProviderType type, *int id, *hash<auto> info) {
        entered = True;
        # refuse a thread that holds the read lock before running any code of the type (qore#8950, qore#9071)
        if (rwlock.readLockOwner()) {
            rwlock.writeLock();
        }
        bool needs_lock = !rwlock.writeLockOwner();
        string path;
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            if (!isAttached(entry)) {
                return <Priv::TypeCacheEntryChange>{};
            }
            path = entry.getPath();
        }
        # a type that the caller may not publish is refused before any of its code runs, such as getPath() in
        # setTypePath() below, outside the cache's lock as in registerType() (qore#6947); an entry detached above is
        # checked by DataProviderTypeEntry itself
        checkSharedCandidate(path, type, info);
        # the type has the path of its entry, as with registerOrReplaceType(); runs outside the lock unless the caller
        # holds it
        bool path_set = setTypePath(type, path);
        on_error if (path_set) {
            clearEntryTypePathOnError(entry, type);
        }
        *int leaf_id = id;
        bool inherited_id = False;
        {
            if (needs_lock) {
                rwlock.readLock();
            }
            on_exit if (needs_lock) {
                rwlock.readUnlock();
            }
            if (!isAttached(entry)) {
                if (path_set) {
                    clearEntryTypePathOnError(entry, type);
                }
                return <Priv::TypeCacheEntryChange>{};
            }
            # a locked entry refuses another type before any code runs
            DataProviderTypeEntryPrivate::checkReplaceType(entry, type);
            # the same type keeps its ID: none is taken from the sequence for it
            if (entry.getType() == type) {
                leaf_id = entry.getEpheremalTypeId();
                inherited_id = !exists id;
            }
        }
        list<string> type_path = DataProvider::getPathList(\path);
        DataProviderTypeEntry leaf = newPathEntry(type_path);
        leaf.setOrReplaceType(type, leaf_id, info);

        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        # the entry and the indexes are changed as a whole, as in registerOrReplaceType(): a stop of the thread is
        # raised after it, never between the store of the type and its built-in mark in copyType(), and no code of the
        # type runs in it (qore#10127)
        *AbstractDataProviderType old_type;
        defer_thread_cancel(sub () {
            *int old_id = entry.getEpheremalTypeId();
            old_type = DataProviderTypeEntryPrivate::commitReplaceType(entry, leaf, inherited_id);
            if (isAttached(entry)) {
                indexReplaced(entry, type, old_type, old_id, type_path);
            }
        });
        return <Priv::TypeCacheEntryChange>{
            "routed": True,
            "old_type": old_type,
        };
    }

    #! Removes a child of an entry of the cache for DataProviderTypeEntry::removeChild() (qore#8950)
    /** The types of the child and of the entries below it are removed from the size and the indexes of the cache
    */
    private:internal hash<Priv::TypeCacheEntryChange> removeEntryChildIntern(reference<bool> entered,
            DataProviderTypeEntry entry, string child) {
        entered = True;
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        if (!isAttached(entry)) {
            return <Priv::TypeCacheEntryChange>{};
        }
        *DataProviderTypeEntry removed = DataProviderTypeEntryPrivate::removeChildChecked(entry, child);
        if (removed) {
            unindexEntry(removed);
            unindexDescendants(removed);
            DataProviderTypeEntryPrivate::unlink(removed);
            # the entries above it that registrations that were rolled back left and that now hold nothing (qore#8961)
            string path = entry.getPath();
            pruneOrphans(getPathChain(DataProvider::getPathList(\path)));
        }
        return <Priv::TypeCacheEntryChange>{
            "routed": True,
            "entry": removed,
        };
    }

    #! Locks the types of an entry of the cache and of the entries below it for DataProviderTypeEntry::lockAll()
    /** Under the cache's lock, so that no registration or removal runs at the same time (qore#8950)
    */
    private:internal hash<Priv::TypeCacheEntryChange> lockEntryAllIntern(reference<bool> entered,
            DataProviderTypeEntry entry) {
        entered = True;
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        if (!isAttached(entry)) {
            return <Priv::TypeCacheEntryChange>{};
        }
        DataProviderTypeEntryPrivate::lockSubtree(entry);
        return <Priv::TypeCacheEntryChange>{"routed": True};
    }

    #! Makes a change of an entry of the cache that runs no code of a type, under the cache's lock (qore#8950)
    /** For DataProviderTypeEntry::lock(), DataProviderTypeEntry::addChild() and
        DataProviderTypeEntry::getCreateChild(), whose changes do not change the indexes: the children that they create
        are entries of the cache, which a removal of their parent detaches, as it is made under the same lock
    */
    private:internal hash<Priv::TypeCacheEntryChange> changeEntryIntern(reference<bool> entered,
            DataProviderTypeEntry entry, code change) {
        entered = True;
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        # the change is made also for an entry that was detached since the caller read its cache, as the entry would
        # make it alone: its link and those of the entries below it were cleared under this lock when it was
        # detached, so a child that it creates is in no cache either
        return <Priv::TypeCacheEntryChange>{
            "routed": True,
            "value": change(),
        };
    }

    #! Runs a read of an entry of the cache under the cache's read lock, for DataProviderTypeEntry::copy() (qore#8950)
    private:internal hash<Priv::TypeCacheEntryChange> readEntryIntern(reference<bool> entered, code read) {
        entered = True;
        bool needs_lock = !rwlock.lockOwner();
        if (needs_lock) {
            rwlock.readLock();
        }
        on_exit if (needs_lock) {
            rwlock.readUnlock();
        }
        read();
        return <Priv::TypeCacheEntryChange>{"routed": True};
    }

    #! Clears an entry of the cache for DataProviderTypeEntry::clear() (qore#8950)
    private:internal hash<Priv::TypeCacheEntryChange> clearEntryIntern(reference<bool> entered,
            DataProviderTypeEntry entry) {
        entered = True;
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        if (!isAttached(entry)) {
            return <Priv::TypeCacheEntryChange>{};
        }
        return <Priv::TypeCacheEntryChange>{
            "routed": True,
            "result": clearEntry(entry),
        };
    }

    #! Removes the types that are not locked from the entry and the entries below it, and the entries that then hold
    #! nothing, as DataProviderTypeEntry::clear() does, also from the size and the indexes of the cache (qore#8950)
    /** The cache's write lock must be held

        @return @ref True if the entry holds nothing afterwards
    */
    private:internal bool clearEntry(DataProviderTypeEntry entry) {
        if (!entry.isLocked() && entry.hasType()) {
            unindexEntry(entry);
            DataProviderTypeEntryPrivate::removeType(entry);
        }
        foreach DataProviderTypeEntry child in (DataProviderTypeEntryPrivate::getOwnChildren(entry)) {
            if (clearEntry(child)) {
                DataProviderTypeEntryPrivate::detachChild(entry, child);
            }
        }
        return !entry.hasType() && !DataProviderTypeEntryPrivate::getOwnChildren(entry);
    }

    #! Removes the type of the given entry from the size and the indexes of the cache, if they have it (qore#8950)
    /** The cache's write lock must be held
    */
    private:internal unindexEntry(DataProviderTypeEntry entry) {
        if (!entry.hasType() || trmap{entry.getPath()} != entry) {
            return;
        }
        --size;
        remove trmap{entry.getPath()};
        *int id = entry.getEpheremalTypeId();
        if (exists id && tmap{id} == entry) {
            remove tmap{id};
        }
    }

    #! Returns the entries of the given path in the cache, from the root, as far as the cache has them
    /** The cache's write lock must be held
    */
    private:internal list<DataProviderTypeEntry> getPathChain(list<string> type_path) {
        list<DataProviderTypeEntry> chain = (root,);
        foreach string node in (type_path) {
            *DataProviderTypeEntry next = DataProviderTypeEntryPrivate::getOwnChild(chain.last(), node);
            if (!next) {
                break;
            }
            chain += next;
        }
        return chain;
    }

    #! Returns the entry that the cache has for the given path, if any; the cache's lock must be held (qore#8950)
    private:internal *DataProviderTypeEntry getPathEntry(list<string> type_path) {
        DataProviderTypeEntry entry = root;
        foreach string name in (type_path) {
            *DataProviderTypeEntry next = DataProviderTypeEntryPrivate::getOwnChild(entry, name);
            if (!next) {
                return;
            }
            entry = next;
        }
        return entry;
    }

    #! Returns a new entry for the given path, which is not attached to the cache (qore#8950)
    /** It is marked shared if the cache is, as the entries of the cache are, so that the type that is set on it is
        published in the process-wide cache
    */
    private:internal DataProviderTypeEntry newPathEntry(list<string> type_path) {
        if (!type_path) {
            # the root's path
            DataProviderTypeEntry rv();
            if (shared) {
                rv.markShared();
            }
            return rv;
        }
        list<string> parent_path = type_path;
        string name = pop parent_path;
        DataProviderTypeEntry rv(parent_path ? "/" + parent_path.join("/") : "/", name);
        if (shared) {
            rv.markShared();
        }
        return rv;
    }

    #! Attaches a new entry that has its type to the cache, with the entries that its path needs (qore#8950)
    /** The path is resolved now, after the code of the entry's type ran, and no code runs until the entries are
        attached.  The cache's write lock must be held.

        @return the entry at the path: the new entry, with the entries that were created for it in \c created (the
        new entry last, for the rollback of the registration, qore#8961), or the entry that the cache has at the path
        if the code of the type created one there, which is not changed; the new entry is then not attached

        @throw DATA-PROVIDER-REGISTRATION-DENIED the cache is the process-wide cache and the calling code is sandboxed
        or acts for sandboxed code
    */
    private:internal hash<Priv::TypeCachePathEntries> attachPathEntry(list<string> type_path,
            DataProviderTypeEntry leaf) {
        if (!type_path) {
            return <Priv::TypeCachePathEntries>{"entry": root};
        }
        list<string> parent_path = type_path;
        pop parent_path;
        hash<Priv::TypeCachePathEntries> entries = getPathEntries(parent_path);
        if (!entries.first) {
            # the parent is an entry of the cache
            *DataProviderTypeEntry entry = DataProviderTypeEntryPrivate::getOwnChild(entries.entry, leaf.getName());
            if (entry) {
                return <Priv::TypeCachePathEntries>{"entry": entry};
            }
        }
        DataProviderTypeEntryPrivate::attachChild(entries.entry, leaf);
        attachPathEntries(entries);
        # the new entries are entries of the cache: changes made through them are made through the cache
        DataProviderTypeEntryPrivate::link(entries.first ?? leaf, self);
        list<DataProviderTypeEntry> created = entries.created ?? ();
        created += leaf;
        return <Priv::TypeCachePathEntries>{
            "entry": leaf,
            "created": created,
        };
    }

    #! Returns the entries of the path that the cache has and that rolled-back registrations left (qore#8961)
    /** The cache's write lock must be held; called after the code of the type ran (qore#8950)
    */
    private:internal *list<DataProviderTypeEntry> getPathOrphans(list<string> type_path) {
        *list<DataProviderTypeEntry> rv;
        DataProviderTypeEntry entry = root;
        foreach string name in (type_path) {
            *DataProviderTypeEntry next = DataProviderTypeEntryPrivate::getOwnChild(entry, name);
            if (!next) {
                break;
            }
            entry = next;
            if (DataProviderTypeEntryPrivate::isOrphan(entry)) {
                rv += entry;
            }
        }
        return rv;
    }

    #! Returns the entry for the given path and the entries that the path needs, which are created detached
    /** The entries of the path that the cache does not have are created as a chain that is not attached to the cache,
        so that a registration that is refused or that fails leaves the cache as it was; attachPathEntries() attaches
        them once the type is accepted (qore#8950).  The cache's write lock must be held, and no code that can change
        the cache (such as code of a type) may run between this call and attachPathEntries(), as the result describes
        the cache as it is now.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the cache is the process-wide cache and the calling code is sandboxed
        or acts for sandboxed code
    */
    private:internal hash<Priv::TypeCachePathEntries> getPathEntries(list<string> type_path) {
        DataProviderTypeEntry entry = root;
        int i = 0;
        for (int e = type_path.size(); i < e; ++i) {
            *DataProviderTypeEntry next = DataProviderTypeEntryPrivate::getOwnChild(entry, type_path[i]);
            if (!next) {
                break;
            }
            entry = next;
        }
        if (i == type_path.size()) {
            return <Priv::TypeCachePathEntries>{"entry": entry};
        }
        # the check of the parent's getCreateChild() and the mark of an entry of the parent's cache, without changing
        # the parent
        if (shared) {
            checkChange(entry.getPath());
        }
        DataProviderTypeEntry first(entry.getPath(), type_path[i]);
        if (shared) {
            first.markShared();
        }
        # the entries below it are created by the detached chain, which marks them as it is marked
        DataProviderTypeEntry leaf = first;
        list<DataProviderTypeEntry> created = (first,);
        while (++i < type_path.size()) {
            leaf = leaf.getCreateChild(type_path[i]);
            created += leaf;
        }
        return <Priv::TypeCachePathEntries>{
            "entry": leaf,
            "parent": entry,
            "first": first,
            "created": created,
        };
    }

    #! Takes over the entries of the path that registrations that were rolled back left, if any (qore#8961)
    /** Once a registration that uses them is accepted, they are entries of the cache like any other: the rollback of
        the registration marks them again.  The cache's write lock must be held.
    */
    private:internal adoptOrphans(*list<DataProviderTypeEntry> orphans) {
        map DataProviderTypeEntryPrivate::setOrphan($1, False), orphans;
    }

    #! Attaches the entries that getPathEntries() created detached, if any (qore#8950)
    private:internal attachPathEntries(hash<Priv::TypeCachePathEntries> entries) {
        if (entries.first) {
            DataProviderTypeEntryPrivate::attachChild(entries.parent, entries.first);
        }
    }

    #! Removes a type from the type cache and returns the removed entry
    /** @param path a \c "/" separated path for the type; this is the lookup index

        @return the type removed or @ref NOTHING if no type was present or if the type or any of its parents is locked
    */
    *DataProviderTypeEntry removeTypeEntry(string path) {
        checkChange(path, True);
        return removeTypeEntryIntern(path);
    }

    #! Removes a type from the type cache and returns the removed entry
    /** @param path a \c "/" separated path for the type; this is the lookup index

        @return the type removed or @ref NOTHING if no type was present

        @throw TYPE-LOCK-ERROR the given type cannot be removed, because it is locked

        @since DataProvider 3.2.1
    */
    *DataProviderTypeEntry removeTypeEntryEx(string path) {
        checkChange(path, True);
        return removeTypeEntryIntern(path, True);
    }

    #! Removes a type from the type cache
    /** @param path a \c "/" separated path for the type; this is the lookup index

        @return the type removed or @ref NOTHING if the type was not present
    */
    *AbstractDataProviderType removeType(string path) {
        checkChange(path, True);
        if (*DataProviderTypeEntry entry = removeTypeEntryIntern(path)) {
            return entry.getType();
        }
    }

    #! Removes a type from the type cache
    /** @param path a \c "/" separated path for the type; this is the lookup index

        @return the type removed or @ref NOTHING if the type was not present

        @throw TYPE-LOCK-ERROR the given type cannot be removed, because it is locked
    */
    *AbstractDataProviderType removeTypeEx(string path) {
        checkChange(path, True);
        if (*DataProviderTypeEntry entry = removeTypeEntryIntern(path, True)) {
            return entry.getType();
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its epheremal ID
    /** @param id the epheremal type ID for the type

        @return the type or @ref NOTHING if the ID is unknown

        @since DataProvider 3.0
    */
    *AbstractDataProviderType lookupTypeFromId(int id) {
        *DataProviderTypeEntry entry = tmap{id};
        if (entry) {
            return entry.getType();
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its epheremal ID
    /** @param id the epheremal type ID for the type

        @return the type or @ref NOTHING if the ID is unknown

        @since DataProvider 3.0
    */
    *DataProviderTypeEntry lookupTypeEntryFromId(int id) {
        return tmap{id};
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its epheremal ID; throws an exception if the ID is unknown
    /** @param id the epheremal type ID for the type

        @return the type

        @throw TYPE-ARG-ERROR Unknown type ID

        @since DataProvider 3.0
    */
    AbstractDataProviderType lookupTypeFromIdEx(int id) {
        *AbstractDataProviderType rv = lookupTypeFromId(id);
        if (!rv) {
            throw "TYPE-ARG-ERROR", sprintf("Cannot find any type with ID %d", id);
        }
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its epheremal ID; throws an exception if the ID is unknown
    /** @param id the epheremal type ID for the type

        @return the type

        @throw TYPE-ARG-ERROR Unknown type ID

        @since DataProvider 3.0
    */
    DataProviderTypeEntry lookupTypeEntryFromIdEx(int id) {
        *DataProviderTypeEntry rv = lookupTypeEntryFromId(id);
        if (!rv) {
            throw "TYPE-ARG-ERROR", sprintf("Cannot find any type with ID %d", id);
        }
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its path
    /** @param path the full path for the type

        @return the type or @ref NOTHING if the path is unknown

        @since DataProvider 3.0
    */
    *AbstractDataProviderType lookupTypeFromPath(string path) {
        if (path !~ /^\//) {
            path = "/" + path;
        }
        *DataProviderTypeEntry entry = trmap{path};
        if (entry) {
            return entry.getType();
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its path only if its registered entry is marked built-in, reading the mark and the type under one read lock (qore#10127)
    /** Used by the tenant type view (DataProviderTypeReadView) for the process-wide branch of its
        lookupTypeFromPath(): an exact registered-path lookup like lookupTypeFromPath(), but the type is returned
        only when the registered entry is marked built-in, so a host-owned, non-built-in type stays hidden from
        tenant-isolated code.

        @param path the full path for the type

        @return the type if the exact registered entry for the path is marked built-in, otherwise @ref NOTHING

        @note the built-in mark and the type are read under a single read lock: registerOrReplaceType() replaces an
        existing entry in place under the write lock, setting the entry's type before its built-in mark, so a reader
        that read the mark and the type without the lock could pair the old mark (built-in) with the new, not yet
        marked type and hand out a type the host has not marked built-in; holding the read lock across both reads
        excludes that writer, so the mark and the type always belong to the same registration (qore#10127)
    */
    private *AbstractDataProviderType lookupBuiltinTypeFromPath(string path) {
        if (path !~ /^\//) {
            path = "/" + path;
        }
        bool needs_lock = !rwlock.lockOwner();
        if (needs_lock) {
            rwlock.readLock();
        }
        on_exit if (needs_lock) {
            rwlock.readUnlock();
        }
        *DataProviderTypeEntry entry = trmap{path};
        if (entry && entry.isBuiltin()) {
            return entry.getType();
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its path
    /** @param path the full path for the type

        @return the type or @ref NOTHING if the path is unknown

        @since DataProvider 3.0
    */
    *DataProviderTypeEntry lookupTypeEntryFromPath(string path) {
        if (path !~ /^\//) {
            path = "/" + path;
        }
        return trmap{path};
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its path; throws an exception if the path is unknown
    /** @param path the full path for the type

        @return the type

        @throw TYPE-ARG-ERROR Unknown type path

        @since DataProvider 3.0
    */
    AbstractDataProviderType lookupTypeFromPathEx(string path) {
        *AbstractDataProviderType rv = lookupTypeFromPath(path);
        if (!rv) {
            throw "TYPE-ARG-ERROR", sprintf("Cannot find any type with path %y", path);
        }
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns a type from its path; throws an exception if the path is unknown
    /** @param path the full path for the type

        @return the type

        @throw TYPE-ARG-ERROR Unknown type path

        @since DataProvider 3.0
    */
    DataProviderTypeEntry lookupTypeEntryFromPathEx(string path) {
        *DataProviderTypeEntry rv = lookupTypeEntryFromPath(path);
        if (!rv) {
            throw "TYPE-ARG-ERROR", sprintf("Cannot find any type with path %y", path);
        }
        return rv;
    }

    #! Returns the number of types in the cache
    int size() {
        return self.size;
    }

    #! Returns True if the cache is empty, False if not
    bool empty() {
        return !size;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the root type entry
    /** @note A change made through the root or an entry below it (DataProviderTypeEntry::setType(),
        DataProviderTypeEntry::setOrReplaceType(), DataProviderTypeEntry::removeChild(), DataProviderTypeEntry::clear(),
        DataProviderTypeEntry::lockAll()) is made through the cache, which indexes it (qore#8950)
    */
    DataProviderTypeEntry getRoot() {
        return root;
    }

    #! Clears the type hierarchy of all non-locked types
    /** The types removed are also removed from the size and the ID and path indexes of the cache (qore#8950)
    */
    clear() {
        checkChange("*", True);
        bool needs_lock = !rwlock.writeLockOwner();
        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }

        # the types removed are also removed from the size and the indexes (qore#8950)
        clearEntry(root);
    }

    # process-wide registry getter (qore#8245)
    #! Returns a list of information for all registered data provider type entries
    /** @return a list of information for all registered data provider type entries

        @note
        - Types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)

        @since DataProvider 3.0
    */
    *list<hash<DataProviderTypeEntryInfo>> listRegisteredTypeEntries() {
        return map $1.getInfo(), trmap.iterator();
    }

    #! Returns a list of registered data provider type paths
    /** @return a list of registered type paths

        @note
        - Types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)
        - This method returns the registered type list immediately from a top-level map

        @since DataProvider 3.0
    */
    *list<string> listRegisteredTypes() {
        return keys trmap;
    }

    #! Returns the paths of the registered types marked as built-in types visible to tenant-isolated code (qore#10127)
    /** Built-in types are the registered types that every tenant-isolated caller sees in addition to its own tenant
        types (see @ref DataProvider::DataProvider::markBuiltinTypes() "DataProvider::markBuiltinTypes()" and
        DataProviderTypeCache::markBuiltin()).  The tenant type view uses this to list the built-in paths without
        building a type tree (qore#10127).

        @return the paths of the built-in registered types, or @ref NOTHING if none are marked

        @note the mark sits on the registered top-level entry; a built-in mark set on a deeper, non-top-level entry is
        still honoured by getType() but is not listed here
    */
    *list<string> listBuiltinTypes() {
        bool needs_lock = !rwlock.lockOwner();
        if (needs_lock) {
            rwlock.readLock();
        }
        on_exit if (needs_lock) {
            rwlock.readUnlock();
        }
        return map $1.key, trmap.pairIterator(), $1.value.isBuiltin();
    }

    #! Returns a list of registered data provider type paths
    /** @return a list of type paths for all registered types and all type members

        This method traverses the entire type hierarchy to return all possible types stored in it

        @note
        - Types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)

        @see listRegisteredTypes() for a similar method that returns only registered types
    */
    *list<string> listTypes() {
        return root.listTypes();
    }

    #! Returns a list of registered data provider type paths where the types are "parent" types
    /** "Parent" types are types where children were added with the parent

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    *list<string> listParentTypes() {
        return root.listParentTypes();
    }

    #! Locks all types
    /** @throw LOCK-ERROR the calling thread holds the read lock of the cache (see getLock())

        @note The types are locked under the cache's write lock, so the call waits while another thread holds it
        (qore#8950)
    */
    lockAll() {
        checkChange("*");
        bool needs_lock = writeLockIntern();
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }
        DataProviderTypeEntryPrivate::lockSubtree(root);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or @ref nothing if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields

        @return the given data provider type; @ref NOTHING is returned if the type cannot be resolved

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    *AbstractDataProviderType getType(string path) {
        return getTypeImpl(path, False);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or throws an exception if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields

        @return the given data provider type; an exception is thrown if the data provider is unknown

        @throw PROVIDER-ERROR the given data provider type path is unknown

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    AbstractDataProviderType getTypeEx(string path) {
        return getTypeImpl(path, True);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or @ref nothing if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields
        @param rec_children_only if @ref True, then only children with fields are returned

        @return the given data provider type; @ref NOTHING is returned if the type cannot be resolved

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    *hash<DataProviderTypeEntryInfo> getTypeInfo(string path, *bool rec_children_only) {
        return getTypeInfoImpl(path, False, rec_children_only);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or throws an exception if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields
        @param rec_children_only if @ref True, then only children with fields are returned

        @return the given data provider type; an exception is thrown if the data provider is unknown

        @throw PROVIDER-ERROR the given data provider type path is unknown

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    hash<DataProviderTypeEntryInfo> getTypeInfoEx(string path, *bool rec_children_only) {
        return getTypeInfoImpl(path, True, rec_children_only);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type and either throws an exception if not present or returns @ref NOTHING
    /** @param path a \c "/" separated path for the type
        @param throw_exception if @ref True then an exception is thrown if the path cannot be resolved, otherwise
        @ref NOTHING is returned
        @param type_loader a closure taking a list of strings giving the full path to the type and returning
        <tt>*AbstractDataProviderType</tt>

        @return the given data provider type or @ref NOTHING is returned if the path cannot be resolved and the
        \a throw_exception argument is @ref False

        @throw PROVIDER-ERROR the given data provider type path is unknown; only thrown if the \a throw_exception
        argument is @ref True

        @note
        - types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)
        - for code that is sandboxed or acts for sandboxed code, which cannot change the process-wide cache of the
          module (see DataProvider::getTypeCache()), \a type_loader is called without the lock of the cache held, so
          that it cannot block the other callers of the cache; the cache is searched again after it returns nothing
    */
    *AbstractDataProviderType getTypeImpl(string path, bool throw_exception, *code type_loader, bool builtin_only = False) {
        # we have to grab the write lock if there is a type_loader
        bool need_lock = !rwlock.lockOwner();
        # the loader of code that cannot change the process-wide cache runs without its lock (issue #7679)
        if (type_loader && need_lock && shared && !DataProvider::mayRegisterShared()) {
            return getTypeWithUnlockedLoader(path, throw_exception, type_loader);
        }
        if (need_lock) {
            if (type_loader) {
                rwlock.writeLock();
            } else {
                rwlock.readLock();
            }
        }
        on_exit if (need_lock) {
            if (type_loader) {
                rwlock.writeUnlock();
            } else {
                rwlock.readUnlock();
            }
        }

        list<string> type_path = DataProvider::getPathList(\path);
        DataProviderTypeEntry type_entry = root;
        foreach string node in (type_path) {
            *DataProviderTypeEntry next_entry = type_entry.getChild(node);
            if (!next_entry) {
                if (!need_lock && type_loader && rwlock.readLockOwner()) {
                    throw "TYPE-CACHE-LOCK-ERROR", "The calling thread is holding the read lock, but the write lock "
                        "must be acquired to load types dynamically with the type loader";
                }

                if (type_loader && (next_entry = type_loader(type_path))) {
                    type_entry = next_entry;
                    break;
                }
                # check for fields
                *AbstractDataProviderType type = type_entry.getType();
                if (type) {
                    if (builtin_only && !type_entry.isBuiltin()) {
                        # the type at this node is registered but not marked built-in: hidden from tenant-isolated
                        # code; report a generic unknown, exposing no field or child names of the hidden type
                        # (qore#10127)
                        if (throw_exception) {
                            throw "PROVIDER-ERROR", sprintf("data provider type path %y is unknown", path);
                        }
                        return;
                    }
                    return getTypeFromFields(path, type, type_path[$#..], throw_exception);
                }
                if (throw_exception) {
                    throw "PROVIDER-ERROR", sprintf("%y: data provider type element %y is unknown in %y; known children: %y",
                        path, node, type_entry.getPath(), type_entry.getChildNames());
                }
                return;
            }
            type_entry = next_entry;
        }

        *AbstractDataProviderType type = type_entry.getType();
        if (builtin_only && exists type && !type_entry.isBuiltin()) {
            # the type is registered but not marked built-in: hidden from tenant-isolated code (qore#10127)
            type = NOTHING;
        }
        if (!type && throw_exception) {
            if (builtin_only) {
                # report a generic unknown, exposing no child names of a hidden subtree to tenant-isolated code
                # (qore#10127)
                throw "PROVIDER-ERROR", sprintf("data provider type path %y is unknown", path);
            }
            throw "PROVIDER-ERROR", sprintf("data provider type path %y does not contain a type but rather is an "
                "intermediate node with children: %y", path, type_entry.getChildNames());
        }
        return type;
    }

    #! Returns the given type for code that cannot change the process-wide cache; the loader runs without the lock
    /** The lock of the process-wide cache is held only to search it, so that a loader that sandboxed code gives cannot
        block the other callers of the cache, which every %Program shares (issue #7679); a loader that returns nothing
        is followed by a new search, as the cache can have changed while it ran
    */
    private:internal *AbstractDataProviderType getTypeWithUnlockedLoader(string path, bool throw_exception,
            code type_loader) {
        list<string> type_path = DataProvider::getPathList(\path);
        if (hasEntry(type_path)) {
            return getTypeImpl(path, throw_exception);
        }
        # the loader runs without the lock held
        *DataProviderTypeEntry type_entry = type_loader(type_path);
        if (!type_entry) {
            # searched again with the lock held: the cache can have changed while the loader ran
            return getTypeImpl(path, throw_exception);
        }
        *AbstractDataProviderType type = type_entry.getType();
        if (!type && throw_exception) {
            throw "PROVIDER-ERROR", sprintf("data provider type path %y does not contain a type but rather is an "
                "intermediate node with children: %y", path, type_entry.getChildNames());
        }
        return type;
    }

    #! Returns @ref True if the cache has an entry for every element of the path
    private:internal bool hasEntry(list<string> type_path) {
        rwlock.readLock();
        on_exit rwlock.readUnlock();

        DataProviderTypeEntry type_entry = root;
        foreach string node in (type_path) {
            *DataProviderTypeEntry next_entry = type_entry.getChild(node);
            if (!next_entry) {
                return False;
            }
            type_entry = next_entry;
        }
        return True;
    }

    # process-wide registry getter (qore#8245)
    #! Returns information for the given data provider type and either throws an exception if not present or returns @ref NOTHING
    /** @param path a \c "/" separated path for the type
        @param throw_exception if @ref True then an exception is thrown if the path cannot be resolved, otherwise
        @ref NOTHING is returned
        @param rec_children_only if @ref True, then only children with fields are returned

        @return information for the given data provider type or @ref NOTHING is returned if the path cannot be
        resolved and the \a throw_exception argument is @ref False

        @throw PROVIDER-ERROR the given data provider type path is unknown; only thrown if the \a throw_exception
        argument is @ref True

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    *hash<DataProviderTypeEntryInfo> getTypeInfoImpl(string path, bool throw_exception, *bool rec_children_only) {
        # we have to grab the write lock if there is a type_loader
        bool need_lock = !rwlock.lockOwner();
        if (need_lock) {
            rwlock.readLock();
        }
        on_exit if (need_lock) {
            rwlock.readUnlock();
        }

        list<string> type_path = DataProvider::getPathList(\path);
        DataProviderTypeEntry type_entry = root;
        foreach string node in (type_path) {
            *DataProviderTypeEntry next_entry = type_entry.getChild(node);
            if (!next_entry) {
                if (throw_exception) {
                    throw "PROVIDER-ERROR", sprintf("%y: data provider type element %y is unknown in %y; known "
                        "children: %y", path, node, type_entry.getPath(), type_entry.getChildNames());
                }
                return;
            }
            type_entry = next_entry;
        }

        return type_entry.getInfo(rec_children_only);
    }

    #! Returns the RWLock to allow for external serialization
    /** @return the lock of the cache

        @throw DATA-PROVIDER-REGISTRATION-DENIED the cache is the process-wide cache of the module
        (DataProvider::getTypeCache()) and the calling code is sandboxed or acts for sandboxed code: the lock
        serializes the changes and lookups of every caller of the module, also of other tenants and of trusted code
        (qore#6749)

        @note Every change of the cache, also one made through its entries (see getRoot()), takes the write lock: a
        thread that holds the read lock gets \c LOCK-ERROR from it, and a thread that holds the write lock must not
        wait for another thread that makes such a change (qore#8950)

        @since DataProvider 3.12 the process-wide cache does not give its lock to sandboxed code
    */
    RWLock getLock() {
        # the lock of the process-wide cache serializes every caller of the module: not handed to sandboxed code
        # (qore#6749)
        if (shared && !DataProviderSandboxState::mayRegisterShared()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", "sandboxed code cannot get the lock of the process-wide data "
                "provider type cache, which serializes the changes and lookups of every caller of the module";
        }
        return rwlock;
    }

    #! Returns the given data provider type and either throws an exception if not present or returns @ref NOTHING
    /** @param path a \c "/" separated path for the type
        @param type the base type for the search
        @param type_path the path in the type for fields leading to the final return type
        @param throw_exception if @ref True then an exception is thrown if the path cannot be resolved, otherwise
        @ref NOTHING is returned

        @return the given data provider type or @ref NOTHING is returned if the path cannot be resolved and the
        \a throw_exception argument is @ref False

        @throw PROVIDER-ERROR the given data provider type path is unknown; only thrown if the \a throw_exception
        argument is @ref True

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    private static *AbstractDataProviderType getTypeFromFields(string path, AbstractDataProviderType type,
            list<string> type_path, bool throw_exception) {
        AbstractDataProviderType curr = type;
        foreach string elem in (type_path) {
            *AbstractDataProviderType new_type = curr.getFieldType(elem);
            if (!new_type) {
                if (throw_exception) {
                    throw "PROVIDER-ERROR", sprintf("%y: field %y is unknown in type %y; known fields: %y", path,
                        elem, curr.getName(), keys curr.getFields());
                }
                return;
            }
            curr = new_type;
        }
        return curr;
    }

    #! Removes a type from the type cache and returns the removed entry
    /** @param path a \c "/" separated path for the type; this is the lookup index
        @param throw_exception if @ref True then an exception is thrown if the type is locked

        @return the type removed or @ref NOTHING if no type was present

        @throw TYPE-LOCK-ERROR the given type cannot be removed, because it is locked
    */
    private *DataProviderTypeEntry removeTypeEntryIntern(string path, *bool throw_exception) {
        list<string> type_path = DataProvider::getPathList(\path);

        if (root.checkLocked(throw_exception)) {
            return;
        }

        DataProviderTypeEntry type_entry = root;
        DataProviderTypeEntry prev;
        # the entries of the path from the root to the parent of the entry
        list<DataProviderTypeEntry> chain = ();

        bool needs_lock = !rwlock.writeLockOwner();
        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }

        string node;
        foreach node in (type_path) {
            *DataProviderTypeEntry next_entry = type_entry.getChild(node);
            if (!next_entry) {
                return;
            }
            prev = type_entry;
            chain += prev;
            type_entry = next_entry;
            if (type_entry.checkLocked(throw_exception)) {
                return;
            }
        }

        *AbstractDataProviderType type = type_entry.getType();
        # cannot be locked; checked above
        if (!type || !prev) {
            return;
        }
        # an attribute of a type (an entry of one of its fields) is not an entry of the cache: refused before the cache
        # changes (qore#8950)
        if (DataProviderTypeEntryPrivate::getOwnChild(prev, node) != type_entry) {
            throw "TYPE-LOCK-ERROR", sprintf("%s/%s is an attribute of the type and cannot be removed", prev.getPath(),
                node);
        }
        # removed as a whole: a stop of the thread is raised after it
        defer_thread_cancel(sub () {
            unindexEntry(type_entry);
            DataProviderTypeEntryPrivate::detachChild(prev, type_entry);
            # the types of the entries below it go with it: the cache no longer has them (qore#8950)
            unindexDescendants(type_entry);
            # the entries above it that registrations that were rolled back left and that now hold nothing (qore#8961)
            pruneOrphans(chain);
        });
        return type_entry;
    }

    #! Removes the types of the entries below the given entry from the size and the indexes of the cache (qore#8950)
    /** Called for an entry that was removed from the cache with its children; the cache's write lock must be held.
        A type is removed only if the indexes have it at that entry
    */
    private:internal unindexDescendants(DataProviderTypeEntry entry) {
        foreach DataProviderTypeEntry child in (DataProviderTypeEntryPrivate::getOwnChildren(entry)) {
            unindexEntry(child);
            unindexDescendants(child);
        }
    }

    #! Undoes a registration of a type when the initialization of the module that made it fails (qore#8961)
    /** Restores the cache as it was before the registration: the type is removed from its entry (and from the
        indexes of the cache), and the entries that the registration created or took over (see adoptOrphans()) are
        removed from the entry up, as long as they hold nothing (no type and no children).  Nothing is changed if the
        type was removed or replaced since.

        An entry that still holds something, such as the entry of another registration, stays, as do the entries
        above it; they are marked, and are removed once they hold nothing: when the rollback of another registration
        or a removal of a type (removeTypeEntryIntern()) removes the last of their children, also if the
        registrations roll back in another order than they were made (on other threads).  A registration that uses
        such an entry since takes it over.  The entries that the cache had before are never removed.

        @param entry the entry of the type
        @param type the type that was registered
        @param owned the entries that the registration created or took over
    */
    private:internal rollbackRegistration(DataProviderTypeEntry entry, AbstractDataProviderType type,
            list<DataProviderTypeEntry> owned) {
        bool needs_lock = !rwlock.writeLockOwner();
        if (needs_lock) {
            rwlock.writeLock();
        }
        on_exit if (needs_lock) {
            rwlock.writeUnlock();
        }

        # the type is still registered in the cache at this entry
        if (entry.getType() != type || trmap{entry.getPath()} != entry) {
            return;
        }
        --size;
        remove tmap{entry.getEpheremalTypeId()};
        remove trmap{entry.getPath()};
        DataProviderTypeEntryPrivate::clearType(entry);

        if (!owned) {
            return;
        }
        map DataProviderTypeEntryPrivate::setOrphan($1, True), owned;
        # the entries of the path in the cache, from the root to the entry
        string path = entry.getPath();
        pruneOrphans(getPathChain(DataProvider::getPathList(\path)));
    }

    #! Removes the marked entries that hold nothing, from the end of the given chain up (qore#8961)
    /** The entries are marked by the rollback of the registration that created them or took them over
        (rollbackRegistration()); unmarked entries and the entries above them stay.  The cache's write lock must be
        held.

        @param chain the entries of a path in the cache, from the root
    */
    private:internal pruneOrphans(list<DataProviderTypeEntry> chain) {
        for (int i = chain.size() - 1; i > 0; --i) {
            DataProviderTypeEntry e = chain[i];
            if (!DataProviderTypeEntryPrivate::isOrphan(e) || e.hasType() || e.getChildNames()) {
                break;
            }
            if (!DataProviderTypeEntryPrivate::removeOwnChild(chain[i - 1], e)) {
                break;
            }
        }
    }

    #! Sets the type of an entry of the given cache; see DataProviderTypeEntry::setType() (qore#8950)
    /** Called by the entry, for the cache that it holds; the methods of the cache are called from its own class, also
        for a cache of a class that inherits it
    */
    private static hash<Priv::TypeCacheEntryChange> setEntryType(DataProviderTypeCache cache,
            DataProviderTypeEntry entry, AbstractDataProviderType type, bool locked) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.setEntryTypeIntern(\entered, entry, type, locked);
        });
    }

    #! Sets or replaces the type of an entry of the given cache; see DataProviderTypeEntry::setOrReplaceType()
    private static hash<Priv::TypeCacheEntryChange> setOrReplaceEntryType(DataProviderTypeCache cache,
            DataProviderTypeEntry entry, AbstractDataProviderType type, *int id, *hash<auto> info) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.setOrReplaceEntryTypeIntern(\entered, entry, type, id, info);
        });
    }

    #! Removes a child of an entry of the given cache; see DataProviderTypeEntry::removeChild()
    private static hash<Priv::TypeCacheEntryChange> removeEntryChild(DataProviderTypeCache cache,
            DataProviderTypeEntry entry, string child) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.removeEntryChildIntern(\entered, entry, child);
        });
    }

    #! Locks the types of an entry of the given cache; see DataProviderTypeEntry::lockAll()
    private static hash<Priv::TypeCacheEntryChange> lockEntryAll(DataProviderTypeCache cache,
            DataProviderTypeEntry entry) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.lockEntryAllIntern(\entered, entry);
        });
    }

    #! Runs a read of an entry of the given cache under its read lock; see readEntryIntern()
    private static hash<Priv::TypeCacheEntryChange> readEntry(DataProviderTypeCache cache, code read) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.readEntryIntern(\entered, read);
        });
    }

    #! Makes a change of an entry of the given cache under its lock; see changeEntryIntern()
    private static hash<Priv::TypeCacheEntryChange> changeEntry(DataProviderTypeCache cache,
            DataProviderTypeEntry entry, code change) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.changeEntryIntern(\entered, entry, change);
        });
    }

    #! Clears an entry of the given cache; see DataProviderTypeEntry::clear()
    private static hash<Priv::TypeCacheEntryChange> clearEntryOf(DataProviderTypeCache cache,
            DataProviderTypeEntry entry) {
        return route(hash<Priv::TypeCacheEntryChange> sub (reference<bool> entered) {
            return cache.clearEntryIntern(\entered, entry);
        });
    }

    #! Makes the given call of a cache, for an entry that has it as its cache (qore#8950)
    /** The entry holds its cache with a weak reference: a call that the cache refuses because another thread is
        destroying it (\c OBJECT-ALREADY-DELETED before the call entered the cache) is not made, and the entry, which
        the cache's destructor detaches, is changed alone; an exception that the call raised is raised
    */
    private:internal static hash<Priv::TypeCacheEntryChange> route(code call) {
        bool entered = False;
        try {
            return call(\entered);
        } catch (hash<ExceptionInfo> ex) {
            if (entered || ex.err != "OBJECT-ALREADY-DELETED") {
                rethrow;
            }
        }
        return <Priv::TypeCacheEntryChange>{};
    }
}
}

# Private namespace
namespace Priv {
#! Gives the entries of a type cache the changes that the cache makes for them (qore#8950)
class DataProviderTypeCachePrivate inherits DataProviderTypeCache {
    #! Sets the type of an entry through its cache; see DataProviderTypeEntry::setType()
    static hash<TypeCacheEntryChange> setEntryType(DataProviderTypeCache cache, DataProviderTypeEntry entry,
            AbstractDataProviderType type, bool locked) {
        return DataProviderTypeCache::setEntryType(cache, entry, type, locked);
    }

    #! Sets or replaces the type of an entry through its cache; see DataProviderTypeEntry::setOrReplaceType()
    static hash<TypeCacheEntryChange> setOrReplaceEntryType(DataProviderTypeCache cache, DataProviderTypeEntry entry,
            AbstractDataProviderType type, *int id, *hash<auto> info) {
        return DataProviderTypeCache::setOrReplaceEntryType(cache, entry, type, id, info);
    }

    #! Removes a child of an entry through its cache; see DataProviderTypeEntry::removeChild()
    static hash<TypeCacheEntryChange> removeEntryChild(DataProviderTypeCache cache, DataProviderTypeEntry entry,
            string child) {
        return DataProviderTypeCache::removeEntryChild(cache, entry, child);
    }

    #! Locks the types of an entry through its cache; see DataProviderTypeEntry::lockAll()
    static hash<TypeCacheEntryChange> lockEntryAll(DataProviderTypeCache cache, DataProviderTypeEntry entry) {
        return DataProviderTypeCache::lockEntryAll(cache, entry);
    }

    #! Reads an entry under the read lock of its cache; see DataProviderTypeEntry::copy()
    static hash<TypeCacheEntryChange> readEntry(DataProviderTypeCache cache, code read) {
        return DataProviderTypeCache::readEntry(cache, read);
    }

    #! Makes a change of an entry through its cache, under its lock; see DataProviderTypeEntry::lock()
    static hash<TypeCacheEntryChange> changeEntry(DataProviderTypeCache cache, DataProviderTypeEntry entry,
            code change) {
        return DataProviderTypeCache::changeEntry(cache, entry, change);
    }

    #! Clears an entry through its cache; see DataProviderTypeEntry::clear()
    static hash<TypeCacheEntryChange> clearEntry(DataProviderTypeCache cache, DataProviderTypeEntry entry) {
        return DataProviderTypeCache::clearEntryOf(cache, entry);
    }
}
}
