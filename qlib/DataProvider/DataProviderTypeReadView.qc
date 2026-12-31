# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderTypeReadView.qc tenant-isolated read view of the data provider type cache

/** DataProviderTypeReadView.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! A read-only, tenant-isolated view of the process-wide data provider type cache (qore#10127)
/** Returned by @ref DataProvider::DataProvider::getTypeCache() "DataProvider::getTypeCache()" (and used by the other
    type reads) to code that is sandboxed and tenant-isolated with exactly one isolation domain.  It exposes only the
    per-tenant types that the host callback returns (see
    @ref DataProvider::DataProvider::setTenantTypeCache() "DataProvider::setTenantTypeCache()") and the built-in types
    of the process-wide cache (see @ref DataProvider::DataProvider::markBuiltinTypes()
    "DataProvider::markBuiltinTypes()"); it never exposes the host-owned, non-built-in entries of the process-wide
    cache, and it refuses every change (all mutators and getLock() raise \c DATA-PROVIDER-REGISTRATION-DENIED), so
    that tenant-isolated code can neither see nor change what the module does for other tenants or for the host.

    The view is a @ref DataProvider::DataProviderTypeCache "DataProviderTypeCache" subclass so that
    @ref DataProvider::DataProvider::getTypeCache() "DataProvider::getTypeCache()" keeps its return type and typed
    callers keep working.  <b>Every public read of the base class is overridden so that it answers from the visible
    types only</b> (the tenant's own types and the process-wide cache's built-in types) and never from the view's own
    empty base members; a read of a host-owned, non-built-in type is reported as unknown.  The reads fall into two
    groups:
    - the single-type reads by path -- getTypeImpl() (and getType()/getTypeEx(), which call it) and the separately
      overridden lookupTypeFromPath()/lookupTypeFromPathEx() -- ask the per-tenant cache first (so a path registered in
      both resolves to the tenant's type) and then
      the process-wide cache with \c builtin_only set, each lookup under the respective cache's read lock.  These copy
      nothing and build no tree; they are live, so they reflect a concurrent host change at once.  lookupTypeFromPath()
      returns a type, which is safe to return live; a not-found error from getType()/getTypeEx() is thrown from the
      visible-only tree (see getTypeImpl()), so its text names only the visible children, never a hidden, host-owned
      type.  Keeping single-type reads off the tree matters for AbstractDataProviderType::getFromInfo(), which calls
      lookupTypeFromPath() once per typed field;
    - the structural, entry, ID and info reads (getRoot(), lookupTypeEntryFromPath(), lookupTypeFromId() and the
      ...Ex()/...EntryFrom... forms, listRegisteredTypeEntries(), listBuiltinTypes(), listParentTypes(), getTypeInfo(),
      getTypeInfoEx(), size(), empty()) answer from a visible-only type tree built lazily and once from a consistent
      snapshot of the two source caches (see getVisibleTree()).  They never hand out an entry of the process-wide tree,
      whose parent and children would lead to hidden types; they return entries of the visible-only tree instead.
      lookupTypeEntryFromPath() is overridden onto the tree (an entry, unlike a type, cannot be returned live), so it
      answers from the snapshot, not live.  The tree is O(N) in the number of visible types only on the first such call
      for a given view object; the ...Ex() forms are not overridden themselves but call an overridden method, so they
      too answer from the visible types.  Note that each
      @ref DataProvider::DataProvider::getTypeCache() "getTypeCache()" call hands a tenant-isolated caller a new view
      object, so a caller that re-reads a structural/entry read through a fresh getTypeCache() each time rebuilds the
      tree once per call; a single-type read by path builds no tree, and a caller that keeps one view amortises any
      tree build over its reads.

    A built-in type is frozen once, when the host marks it (see DataProviderTypeCache::markBuiltin()); the per-tenant
    cache freezes its own types when it registers them; so the single-type path reads freeze nothing per read.  A
    structural read taken from the cached snapshot can lag a concurrent host change that a live single-type read would
    show, but it never exposes a hidden type: the snapshot captures each visible type's type, epheremal ID and
    information together with its built-in mark under the source cache's read lock, so an in-place host registration
    running after the snapshot cannot place its type in the built tree; the lazy build stores the tree only when it is
    complete.

    The view covers the reads of types.  The information of an action contains the types of its options and of its
    output, also types of the host that are not marked as built-in.
*/
public class DataProviderTypeReadView inherits DataProviderTypeCache {
    private:internal {
        #! the process-wide type cache, whose built-in types the view exposes (qore#10127)
        DataProviderTypeCache proc;

        #! the per-tenant type cache the host callback returned, or @ref nothing if there is none (qore#10127)
        *DataProviderTypeCache tenant;

        #! the visible-only type tree, built lazily on the first getRoot() call and then reused (qore#10127)
        *DataProviderTypeCache visible_tree;
    }

    #! Builds the view for the calling tenant
    /** @param proc the process-wide type cache
        @param tenant the per-tenant type cache the host callback returned, or @ref nothing if there is none; its
        types are exposed before the built-in types of \a proc, so a path registered in both resolves to the tenant's
        type

        @note nothing is copied here: the view holds references to \a proc and \a tenant and forwards each read to
        them (qore#10127)
    */
    constructor(DataProviderTypeCache proc, *DataProviderTypeCache tenant) : DataProviderTypeCache() {
        self.proc = proc;
        self.tenant = tenant;
    }

    #! Forwards a type read: the tenant's own types first, then the process-wide cache's built-in types (qore#10127)
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields
        @param throw_exception if @ref True, an unknown path throws instead of returning @ref NOTHING
        @param type_loader ignored: tenant-isolated code loads no type module on demand, into either cache (qore#9062,
        qore#10127)
        @param builtin_only ignored: the view is itself the built-in gate, so it never widens what it exposes

        @return the given data provider type, or @ref NOTHING (when \a throw_exception is @ref False) if it cannot be
        resolved as a tenant type or a built-in type

        @throw PROVIDER-ERROR \a throw_exception is set and the path is neither a tenant type nor a built-in type

        @note the per-tenant cache is asked without throwing, so that a path it does not have falls through to the
        built-in types; the process-wide cache is asked with \c builtin_only set <b>and without letting it throw</b>, so
        it returns a type only if the type-bearing entry is marked built-in and never a host-owned, non-built-in type.
        A not-found error is produced here, from the visible-only tree, so its text lists only this view's visible
        children and never a hidden, host-owned type of the process-wide tree (the process-wide cache's own not-found
        error would name the children of its tree, hidden ones included) (qore#10127)
    */
    *AbstractDataProviderType getTypeImpl(string path, bool throw_exception, *code type_loader,
            bool builtin_only = False) {
        # the tenant's own types first: a path registered in both the tenant cache and the process-wide cache resolves
        # to the tenant's type (qore#10127)
        if (tenant) {
            *AbstractDataProviderType t = tenant.getTypeImpl(path, False);
            if (exists t) {
                return t;
            }
        }
        # then the process-wide cache, taking only a built-in-marked entry (builtin_only), gated under its read lock,
        # but WITHOUT letting it throw: its not-found error would name the children of its own tree, hidden types
        # included, so the view must produce every not-found error itself, from the visible types only (qore#10127)
        *AbstractDataProviderType t = proc.getTypeImpl(path, False, NOTHING, True);
        if (exists t) {
            return t;
        }
        if (throw_exception) {
            # throw from the visible-only tree, the single place every not-found error of the view is made: its text
            # lists this view's visible children (the tenant's own types and the built-in types) and never a hidden,
            # host-owned type of the process-wide tree.  Errors are rare, so building the tree here does not add to the
            # per-read cost of a type that resolves (qore#10127)
            return getVisibleTree().getTypeImpl(path, True, NOTHING);
        }
        return NOTHING;
    }

    #! Returns the root entry of a visible-only type tree built lazily from the tenant and built-in types (qore#10127)
    /** The tree is built once, on the first call, and reused.  It is the only read that is O(N) in the number of
        built-in types, so it is paid only when a caller enumerates the whole tree, not on every type read (qore#10127).

        @note building the tree twice (if two threads call this before it is built) is harmless: each build produces an
        equivalent tree and the last assignment wins; the per-read forwarding never uses the tree
    */
    DataProviderTypeEntry getRoot() {
        return getVisibleTree().getRoot();
    }

    #! Returns the tenant's type paths together with the process-wide cache's built-in type paths (qore#10127)
    /** @return the tenant's full type-path list and the built-in registered type paths of the process-wide cache, the
        tenant's taking precedence for a shared path; built without a type tree (qore#10127)
    */
    *list<string> listTypes() {
        hash<string, bool> seen = {};
        list<string> ret = ();
        if (tenant) {
            foreach string p in (tenant.listTypes()) {
                if (!seen{p}) {
                    seen{p} = True;
                    ret += p;
                }
            }
        }
        foreach string p in (proc.listBuiltinTypes()) {
            if (!seen{p}) {
                seen{p} = True;
                ret += p;
            }
        }
        return ret;
    }

    #! Returns the tenant's registered type paths together with the process-wide cache's built-in type paths (qore#10127)
    /** @return the tenant's registered type paths and the built-in registered type paths of the process-wide cache,
        the tenant's taking precedence for a shared path (qore#10127)
    */
    *list<string> listRegisteredTypes() {
        hash<string, bool> seen = {};
        list<string> ret = ();
        if (tenant) {
            foreach string p in (tenant.listRegisteredTypes()) {
                if (!seen{p}) {
                    seen{p} = True;
                    ret += p;
                }
            }
        }
        foreach string p in (proc.listBuiltinTypes()) {
            if (!seen{p}) {
                seen{p} = True;
                ret += p;
            }
        }
        return ret;
    }

    #! Returns a visible type entry from its path, or @ref nothing (qore#10127)
    /** @note answers from the visible-only tree, so the returned entry and its parent and children expose only the
        tenant's own types and the built-in types, never a host-owned, non-built-in type of the process-wide tree
        (qore#10127)
    */
    *DataProviderTypeEntry lookupTypeEntryFromPath(string path) {
        return getVisibleTree().lookupTypeEntryFromPath(path);
    }

    #! Returns a visible type from its path, or @ref nothing (qore#10127)
    /** Looks up exactly the registered path, like the base
        @ref DataProvider::DataProviderTypeCache::lookupTypeFromPath() "DataProviderTypeCache::lookupTypeFromPath()":
        an exact entry in the registered-type map, with no descent into a type's fields, so a path that is not a
        registered type (a path into a type's fields, or a trailing or doubled slash) answers @ref nothing for
        tenant-isolated code exactly as it does for host code.  Visible only and live: the tenant's own types first
        (the tenant owns all its types, so each is visible), then a built-in-marked type of the process-wide cache; a
        host-owned, non-built-in type stays hidden.  No type tree is built, so AbstractDataProviderType::getFromInfo(),
        which calls getTypeCache().lookupTypeFromPath() once per field that references a type by path, pays no per-read
        snapshot cost; a descending single-type read is still available through getType()/getTypeImpl() (qore#10127)
    */
    *AbstractDataProviderType lookupTypeFromPath(string path) {
        # the tenant's own types first: an exact registered-path lookup like the base, never a descent into fields
        if (tenant) {
            *AbstractDataProviderType t = tenant.lookupTypeFromPath(path);
            if (exists t) {
                return t;
            }
        }
        # then the process-wide cache, but only a built-in-marked type: a host-owned, non-built-in type stays hidden
        # from tenant-isolated code; the exact registered entry like the base, with no descent.  The built-in mark
        # and the type are read under one read lock inside lookupBuiltinTypeFromPath(), so a concurrent in-place type
        # replacement cannot pair the old built-in mark with the new, not yet marked type (qore#10127)
        return proc.lookupBuiltinTypeFromPath(path);
    }

    #! Returns a visible type entry from its epheremal ID, or @ref nothing (qore#10127)
    /** @note answers from the visible-only tree, which preserves each visible type's epheremal ID; an ID that belongs
        only to a hidden, host-owned type is unknown to the view, and the returned entry is a visible-tree entry
        (qore#10127)
    */
    *DataProviderTypeEntry lookupTypeEntryFromId(int id) {
        return getVisibleTree().lookupTypeEntryFromId(id);
    }

    #! Returns a visible type from its epheremal ID, or @ref nothing (qore#10127)
    *AbstractDataProviderType lookupTypeFromId(int id) {
        return getVisibleTree().lookupTypeFromId(id);
    }

    #! Returns information for the given visible type, or @ref nothing (qore#10127)
    *hash<DataProviderTypeEntryInfo> getTypeInfo(string path, *bool rec_children_only) {
        return getVisibleTree().getTypeInfo(path, rec_children_only);
    }

    #! Returns information for the given visible type; throws if the path is not a visible type (qore#10127)
    hash<DataProviderTypeEntryInfo> getTypeInfoEx(string path, *bool rec_children_only) {
        return getVisibleTree().getTypeInfoEx(path, rec_children_only);
    }

    #! Returns information for the given visible type, from the visible-only tree (qore#10127)
    /** getTypeInfo() and getTypeInfoEx() delegate to this hook in the base; it is also public, so it is overridden
        here as well (as getTypeImpl() is) so that a direct call answers from the visible types and never describes a
        host-owned, non-built-in type (qore#10127)
    */
    *hash<DataProviderTypeEntryInfo> getTypeInfoImpl(string path, bool throw_exception, *bool rec_children_only) {
        return getVisibleTree().getTypeInfoImpl(path, throw_exception, rec_children_only);
    }

    #! Returns the number of visible types (the tenant's own types plus the built-in types) (qore#10127)
    int size() {
        return getVisibleTree().size();
    }

    #! Returns @ref True if the view exposes no visible type (qore#10127)
    bool empty() {
        return getVisibleTree().empty();
    }

    #! Returns information for all visible registered type entries (qore#10127)
    *list<hash<DataProviderTypeEntryInfo>> listRegisteredTypeEntries() {
        return getVisibleTree().listRegisteredTypeEntries();
    }

    #! Returns the paths of the visible built-in registered types (qore#10127)
    /** @note the tenant's own types are not built-in types; only the process-wide cache's built-in types that the
        view exposes are listed here (qore#10127)
    */
    *list<string> listBuiltinTypes() {
        return getVisibleTree().listBuiltinTypes();
    }

    #! Returns the paths of the visible registered "parent" types (qore#10127)
    *list<string> listParentTypes() {
        return getVisibleTree().listParentTypes();
    }

    #! Builds and caches the visible-only type tree on first use (qore#10127)
    private:internal DataProviderTypeCache getVisibleTree() {
        # built once, lazily: getRoot() is a rare call, so the visible-only tree is built only when a caller asks for
        # it, not on every type read (qore#10127)
        if (!exists visible_tree) {
            visible_tree = DataProviderTypeReadView::buildVisibleTree(proc, tenant);
        }
        return visible_tree;
    }

    #! Builds a plain (non-view, non-shared) cache holding only the visible types: the tenant's own and the built-in
    #! ones (qore#10127)
    /** @param proc the process-wide type cache
        @param tenant the per-tenant type cache, or @ref nothing

        @return a fresh cache holding the visible types, the tenant's taking precedence for a shared path; its entries,
        root and indexes therefore expose only visible types (a namespace with no visible type below it is absent)
    */
    private:internal static DataProviderTypeCache buildVisibleTree(DataProviderTypeCache proc,
            *DataProviderTypeCache tenant) {
        DataProviderTypeCache tree();
        # take a consistent snapshot of the source caches under their read locks, capturing each visible type's type,
        # epheremal ID and free-form information together with its built-in mark, then build the tree after releasing
        # the locks: the structural reads (listRegisteredTypes()/lookupTypeEntryFromPath() read the cache's trmap,
        # isBuiltin() reads the entry's flag, and getType()/getEpheremalTypeId()/getFreeFormInfo() read the entry's
        # values) must not race a concurrent registerType/registerOrReplaceType/markBuiltin/removeType that runs under
        # the cache's write lock, which could crash libqore or, worse, pair a mark read taken before an in-place type
        # replacement with a type read taken after it, letting a hidden host type into the kept tree; so the snapshot
        # hands out plain values, never entries whose getType()/getEpheremalTypeId()/getFreeFormInfo() a caller would
        # re-read after the lock is released.  Only type code (freeze()) runs outside the lock, as the cache's own
        # discipline requires (qore#10127)
        list<hash<auto>> tenant_entries = DataProviderTypeReadView::snapshot(tenant, False);
        list<hash<auto>> proc_entries = DataProviderTypeReadView::snapshot(proc, True);

        # the tenant's types first, so that a path registered in both resolves to the tenant's type (qore#10127)
        hash<string, bool> tenant_paths = {};
        foreach hash<auto> ti in (tenant_entries) {
            # the type was captured under the snapshot's read lock and is held live here (qore#10127)
            AbstractDataProviderType type = ti.type;
            # freeze the type so one tenant interface cannot change it for the tenant's others; a type the calling
            # tenant owns cannot be frozen and is exposed as-is (qore#10127)
            try {
                type.freeze();
            } catch (hash<ExceptionInfo> ex) {
                if (_dp_caller_end_errors{ex.err}) {
                    # a thread-stop, program-interrupt or sandbox-limit exception ends the calling thread or its
                    # Program: it must propagate, never be swallowed by this expose-as-is path (qore#10127)
                    rethrow;
                }
                # freeze() refused the type (ex: the calling tenant owns it): expose it unchanged
            }
            DataProviderTypeReadView::addVisibleType(tree, ti.path, type, ti.id, ti.free_form, False);
            tenant_paths{ti.path} = True;
        }
        # then the built-in types of the process-wide cache, but never a path the tenant already provides (qore#10127)
        foreach hash<auto> ti in (proc_entries) {
            if (tenant_paths{ti.path}) {
                continue;
            }
            # the built-in types are already frozen (the process-wide cache froze them at registration and
            # markBuiltin() freezes them again), so they are not frozen here (qore#10127)
            DataProviderTypeReadView::addVisibleType(tree, ti.path, ti.type, ti.id, ti.free_form, True);
        }
        return tree;
    }

    #! Snapshots the cache's types under its read lock -- only the built-in ones when \a builtin_only is set,
    #! otherwise all of them -- capturing each type's value, epheremal ID, information and mark together, so no read
    #! of them races a concurrent change under the write lock (qore#10127)
    /** @param cache the source cache, or @ref nothing for an empty snapshot
        @param builtin_only if @ref True, include only entries marked as built-in types

        @return for each included entry, a hash with its \c "path", the captured \c "type" (held live), its epheremal
        \c "id" and its \c "free_form" information, all read under the one read lock.  The view hands out these plain
        values and never an entry, so a caller cannot re-read getType()/getEpheremalTypeId()/getFreeFormInfo() after
        the lock is released and so cannot pair the built-in mark read here with a type an in-place
        registerOrReplaceType() wrote afterwards.  Only type code (freeze()) runs on the captured type outside the lock
    */
    private:internal static list<hash<auto>> snapshot(*DataProviderTypeCache cache, bool builtin_only) {
        list<hash<auto>> ret = ();
        if (!exists cache) {
            return ret;
        }
        # take the read lock re-entrantly in case the calling thread already holds it (qore#10127)
        bool needs_lock = !cache.rwlock.lockOwner();
        if (needs_lock) {
            cache.rwlock.readLock();
        }
        on_exit if (needs_lock) {
            cache.rwlock.readUnlock();
        }
        foreach string path in (cache.listRegisteredTypes()) {
            *DataProviderTypeEntry entry = cache.lookupTypeEntryFromPath(path);
            if (!exists entry) {
                continue;
            }
            # read the built-in mark and, below, the type/ID/information under this one read lock, so that a
            # concurrent in-place registerOrReplaceType() (which writes the type and then the mark under the write
            # lock) can never be observed half-applied (qore#10127)
            if (builtin_only && !entry.isBuiltin()) {
                continue;
            }
            # capture the type, epheremal ID and free-form information together with the mark; skip an entry whose
            # type a concurrent clear()/removeType already cleared (getType() -> NOTHING; fail-safe, qore#10127)
            *AbstractDataProviderType type = entry.getType();
            if (!exists type) {
                continue;
            }
            ret += {
                "path": path,
                "type": type,
                "id": entry.getEpheremalTypeId(),
                "free_form": entry.getFreeFormInfo(),
            };
        }
        return ret;
    }

    #! Registers a visible type in the given visible-only tree, preserving its epheremal ID and free-form info
    #! (qore#10127)
    /** @param tree the visible-only tree being built (a plain cache, not a view, so its base registration runs)
        @param type the type captured under the source cache's read lock; the caller holds it live, so the
        registration never sees a NOTHING type from a concurrent host removeType/clear (qore#10127)
        @param id the epheremal type ID captured with the type under the same read lock (qore#10127)
        @param free_form the free-form information captured with the type under the same read lock (qore#10127)
    */
    private:internal static addVisibleType(DataProviderTypeCache tree, string path, AbstractDataProviderType type,
            *int id, *hash<auto> free_form, bool builtin) {
        # the visible tree is not shared, so this registration runs no sandbox check and no (re-)publication; it
        # preserves the epheremal ID so that the type's ID is stable for the tenant (qore#10127)
        tree.registerOrReplaceType(path, type, id, free_form);
        if (builtin) {
            if (*DataProviderTypeEntry e = tree.lookupTypeEntryFromPath(path)) {
                DataProviderTypeEntryPrivate::setBuiltin(e, True);
            }
        }
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    registerType(string path, AbstractDataProviderType type, bool locked = False, *bool set_rollback, *bool builtin) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("register a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    bool registerOrReplaceType(string path, AbstractDataProviderType type, *int id, *hash<auto> info) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("register a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    *DataProviderTypeEntry removeTypeEntry(string path) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("remove a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    *DataProviderTypeEntry removeTypeEntryEx(string path) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("remove a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    *AbstractDataProviderType removeType(string path) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("remove a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    *AbstractDataProviderType removeTypeEx(string path) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("remove a data provider type");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    clear() {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("clear the data provider type "
            "cache");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    lockAll() {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("lock all data provider types");
    }

    #! Refused: the view is read-only (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always

        @note the base implementation's change check is a no-op on the view (the view is not shared), so this override
        is required for the view to refuse a built-in mark as the class contract requires (qore#10127)
    */
    markBuiltin(string path) {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("mark a data provider type as "
            "built-in");
    }

    #! Refused: the view is read-only, so there is no lock to take (qore#10127)
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED always */
    RWLock getLock() {
        throw "DATA-PROVIDER-REGISTRATION-DENIED", DataProviderTypeReadView::refusal("get the lock of the data "
            "provider type cache");
    }

    #! Returns the text of a refusal
    private:internal static string refusal(string what) {
        return sprintf("tenant-isolated code cannot %s: the data provider type cache it sees is a read-only, "
            "per-tenant view (qore#10127)", what);
    }
}
}
