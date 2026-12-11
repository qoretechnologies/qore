# Sandbox raw datasource policy (qore#8320)

Copyright (C) 2026 Qore Technologies, s.r.o.

Status: implemented (qore#8320, on the destination options of qore#8343 and the driver declarations of qore#8346,
with the provider-module bound result of `get_ds_string_ex()` of qore#8361).  This document describes the implemented design.

## Need

Qorus drops `PO_NO_NETWORK | PO_NO_DATABASE` from its sandbox parse options (qorus#1519), so that sandboxed interfaces
can import the qlib modules that use those domains (a prerequisite of qore#8287).  Qorus keeps its contract (#856):
sandboxed code may **use** the datasources and pools that its host or group provides, but may **not** connect to a
target of its own (a DSN, a connection string, an option hash, a setter or an option that changes the target of a
datasource it was given).  Today the only Qore-side guard is the caller's `PO_NO_DATABASE`
(`SandboxManager::isCallerRestricted(DOM_DATABASE)` in SqlUtil, DbDataProvider and ConnectionProvider), which the
parse-option change removes.  Qorus needs a guard that does not depend on the parse options, and a constant to detect
it, so that #1519 is enabled only on an SDK that has it.

Qore 3.0 is the first version with `SandboxManager` (no released version has it).  The one change that code without
a sandbox can see is that a datasource whose chooser is restricted by `PO_NO_DATABASE` is refused at open (also when
library code creates it for such code); it has a compatibility note in the 3.0 release notes.

## What exists already

A datasource records **the code that chose its connection** (qore#6142, #7910): `qore_ds_option_setter` records
(`include/qore/intern/qore_ds_private.h`) for its creators (`qore_ds_make_creators()`) and for the setter of each
connection value (`ManagedDatasource::setPending*()`, `param_setter[QDCP_*]`), each holding the policy manager of the
sandbox that governed that code (read live; fail closed).  `Datasource::open()` (`lib/Datasource.cpp`) →
`checkConnectTargets()` walks them (`getConnectChoosersIntern()`) and applies their network and filesystem policies to
the destinations the driver reports.  Every core open goes through `Datasource::open()` (the only driver open call is
`qore_dbi_private::init()`); a pool's connections are opened with the pool's records
(`DatasourceConfig::get()`/`createPoolConnection()`), and copies keep the value setters (`getCopySnapshot()`).

Gaps that this design closes:
- option setters are not choosers (the core records them but cannot tell which options choose the target; only
  module-jni adds its own with `addOptionChooser()`); this is also a gap of the existing network/filesystem check,
  filed as **qore#8343**, which this work fixes in the core;
- a copy merges the copier into the creators and drops the creators equivalent to it
  (`qore_ds_merge_creators()`), so copiers cannot be told from creators;
- `DatasourceCreatorSnapshot::newDatasource()` overrides only the domains of its records: the policy manager recorded
  is the running code's.

## Design

### API

`SandboxManager` (`lib/QC_SandboxManager.qpp`, `QoreSandboxManager` in `include/qore/QoreSandboxManager.h`):

- `nothing setRawDatasourcePolicy(bool allow)`: whether the code that the sandbox governs may choose the connection
  target of a datasource (construct a `Datasource` or `DatasourcePool` from a driver and parameters, a connection string
  or an option hash; deserialize one; change its target with a value setter or a destination option).  Allowing goes
  through `qore_sandbox_manager_check_change()`; denying is always allowed; the setter takes a
  `QoreRestrictionChangeHelper` like `setUncontrolledApiPolicy()`.
- `bool getRawDatasourcePolicy()`: the **effective** policy: true if the stored setting allows raw datasources, **or**
  if the manager allows uncontrolled APIs and restricts neither files nor the network (uncontrolled APIs reach any
  database through JDBC or Python, so a raw denial would be incoherent where the code can use them: the
  uncontrolled-API rule).  A manager that restricts files or the network refuses the code the uncontrolled APIs that do
  not enforce that class (qore#7832; "Restriction Classes of Uncontrolled APIs" in `222_sandboxing`), so its raw
  denial holds (fail-closed, decided for qore#7832).  The same holds for code that its parse options, or those of the
  code that it acts for, restrict from a class (`PO_NO_FILESYSTEM`, `PO_NO_NETWORK`, `PO_NO_EXTERNAL_PROCESS`): the
  creation-time walk checks `qore_get_caller_restricted_domains()`, and a chooser record decides at open from its
  `caller_domains` (captured at creation, nothing new) and the live policy: setting, or effective policy if
  `caller_domains` has no restriction class.  For a composition: the setting of every member, or every member
  allows uncontrolled APIs and none restricts a class; an empty composition denies.  `getConfiguration()` reports the
  stored setting (`raw_datasource_policy`) and the effective one is documented.
- `static bool isRawDatasourceCreationAllowed()`: whether the calling code may choose a datasource target: every
  sandbox that governs it (as `isUncontrolledApiAllowed()` resolves them, including the sandbox of the objects whose
  methods are on the call stack) has an effective allow, **and** the calling code is not restricted by
  `PO_NO_DATABASE`.
- `SandboxConfigInfo.raw_datasource_policy`, `getConfiguration()` and `copy()` carry the **stored** setting, never the
  effective one, so that a manager that allows uncontrolled APIs and denies raw datasources copies as denying them, and
  stays so when the copy's uncontrolled policy is denied (tested).
- C++: a `std::atomic<bool>` beside `uncontrolled_api_allowed` in `qore_fs_security_private` (no ABI change), with
  `getRawDatasourcePolicy()`/`setRawDatasourcePolicy()` on `QoreSandboxManager`.

**Default: deny**, as for the filesystem, network and uncontrolled-API policies of a new manager.  Managers
that Qore builds internally set it explicitly: the confinement manager of `callWithFilesystemRoot()` (which sets only
the uncontrolled policy today) allows raw datasources, so trusted code inside a confinement keeps them.
`restricts()`, `trustsUncontrolledApis()` and the trusted-sandbox examples are unchanged: they never read the raw
setting, and a manager that denies raw datasources effectively denies uncontrolled APIs or restricts files or the
network, so it is already restricted.  The thread walk (`qore_thread_sandbox_allows_raw_datasources()`) reads the
stored settings; if one denies, it allows only if `qore_thread_sandbox_uncontrolled_api_state()` reports the
uncontrolled APIs usable with no class restricted.  A datasource records the policy without the confinements of
`callWithFilesystemRoot()` (`qore_find_thread_sandbox_raw_policy_manager_ref()`): a confinement restricts only the file
system of the code inside it, which may still use uncontrolled APIs, so its file rules are not a restriction class
for raw datasources.

### The choosers that the raw check counts

At open, the raw check judges **who chose the target in use**:

1. the creators (unchanged records, see "Copies");
2. the setters of the connection values (`param_setter[QDCP_*]`, as today);
3. **the setters of destination options** (new, qore#8343): a DBI driver declares the options that choose the target
   with a new option flag `QDBI_OPT_DESTINATION` in its option table (module-odbc `conn`, module-jni `url`, any driver
   option that names a DSN, TNS alias, file or URL); `qore_ds_private::setOption()` keeps recording the setter of every
   option, and the chooser walk adds the setters of the options in use that the driver declares as destinations.  For a
   driver that declares **no** destination option (an older ABI, or a driver not updated yet), the setter of **every**
   option in use is counted (fail closed).  The network/filesystem check uses the same walk, which fixes qore#8343.

The **copiers** are not counted by the raw check (below).

### Enforcement: at open (one choke point)

In `Datasource::open()`, with the chooser walk of `checkConnectTargets()` and before the driver is called: if the
effective raw policy of the recorded manager of **any** counted chooser denies, or a counted chooser's recorded
`caller_domains` include DATABASE (so that the boundary agrees with `isRawDatasourceCreationAllowed()` for hosts that
keep `PO_NO_DATABASE`), the open raises **`DATASOURCE-ACCESS-DENIED`** (a code in the `*-ACCESS-DENIED` family that callers already
classify; `SANDBOX-ACCESS-ERROR` stays for sandbox API misuse).  The
message names the chooser ("the creator", "the setter of the user name", "the setter of option 'conn'") and never the
target or credentials.

This covers every constructor (C++ and Qore, string, hash and driver forms, a DSN in the driver argument),
deserialization (the deserializing code is the creator), the value setters, destination options,
`setPendingConnectionValues()` and the connections a pool grows.  Because the managers are read live, a policy denied
after creation applies at the next `open()`, and at the next reconnect that a driver makes on its own.

DBI rule (documented): a driver connects only from its open function and from its own reconnect of an open
connection, which reuses the values and targets already checked; it must not connect from an option setter on an open
connection.  No current driver does; the DBI docs say so.  Before its own reconnect, a driver calls
`qore_dbi_check_reconnect()` (`qore_ds_private::checkReconnect()`, qore#8669), which applies the decisions of `open()`
with the policies in force then: `checkRawDatasourceChoosers()` (`DATASOURCE-ACCESS-DENIED`), then the live
restricting managers (a record that cannot be read refuses), then each checked target again without DNS (the pinned
addresses with their host name, so host patterns apply; UNIX sockets with `qore_socket_check_unix_sandbox_rules()`);
a connection opened unchecked that a manager restricts now is refused (`NETWORK-ACCESS-DENIED`), as the driver would
resolve and reach destinations never checked.  A `DBI_CAP_LOCAL_ONLY` driver checks its paths itself.  On a refusal the
driver does not connect and calls `Datasource::connectionAborted()`, so the next use reopens through `open()`.  The
`dbitestnet` mock driver (`modules/dbi_test`) reports its host and port (or a UNIX socket) as its target and reconnects
with its `dbitest-reconnect` command (`examples/test/qore/classes/Datasource/driver-reconnect-sandbox.qtest`).

### Copies: copier records

`copy()`, the C++ copy constructors and `DatasourceConfig`'s copy keep the creators **unchanged** and add the copier
as a record flagged as a copier (`qore_ds_option_setter::isCopier()`, `getCopier()`), kept with the creators.
`isEquivalent()` compares the flag, so a copier never replaces a creator of the same code.  The network/filesystem
check, the uncontrolled-API aggregate and the driver API (`QoreDatasourceConnectChoosers`) count every record; the raw
check skips the copiers.  A copy repeats its original's target, chosen by the original's choosers, so sandboxed code
may copy a datasource it was lent; and a target that sandboxed code chose itself stays its own after a copy (create,
copy, open is refused: the original creator record is kept).

### Creator snapshots

`DatasourceCreatorSnapshot` (used by `DatasourceConnection` for every connection of a lent `db://` connection, by
`pingImpl()` and `AbstractConnection::get()`/`getLentTargetSource()`) keeps its creator's **record** (the policy
manager and domains of the code that created the snapshot).  `newDatasource()` creates the datasource directly
(`ds_create_from_hash()`/`ds_create_from_conf()`, not through the Qore constructor) with that record as its *chooser
source* (`qore_ds_private::chooser_source`, set by `Datasource(DBIDriver*, DatasourceStatementHelper*, source)` and
cleared with `clearChooserSource()` before the datasource is returned): **every** record that the construction makes
(the creator, the setters of the connection values and of the options) takes the domains and the raw-policy manager of
the source.  The source is passed explicitly into that one construction, not through a thread-local, so no other
datasource created on the thread meanwhile (a driver load, nested code) inherits it.  The network/filesystem check
keeps the running code's manager for those records (the borrower's network policy still applies to the destinations),
so each record carries both: the raw-policy manager (`raw_policy`, referenced, with `allows_raw` captured for code with
no manager) and the destination-policy manager.

Forging: sandboxed code can construct a snapshot, but it captures its own record and is refused; a subclass that calls
`takeCreatorSnapshot()` captures itself; a changed `ds_urlh` drops the snapshot.

### Datasources from a lent datasource or pool

The qlib sites that build a helper connection from a datasource or pool they were given cannot use `copy()`, which keeps
the type: `SqlUtil.qm` `sqlutil_get_connection_ds()` (a pool from a Datasource), `SqlUtil/AbstractTable.qc` `exec_ds`,
`MysqlSqlUtil.qm` `seqds` and the view probe (a Datasource from an AbstractDatasource that may be a pool).  They use
`AbstractDatasource::newDatasource()` and `AbstractDatasource::newPool(int min, int max)` instead of `getConfigHash()`:
methods of `Datasource` and `DatasourcePool` that carry **everything a copy carries** (the pending connection values
with their setters, every option with its setter, the creators unchanged; from a pool, `DatasourceConfig`'s values and
setters), with the caller added as a copier; the base implementation in `AbstractDatasource` (for other subclasses)
uses `getConfigHash()`, so the caller chooses.  They return `AbstractDatasource` (class initialization order).  A pool
made from a datasource keeps a setter per value and per option (`DatasourceConfig::param_setters`/`opt_setters`).  A
pool made from a pool keeps neither the event queue nor the warning callback of its source (they are the source's
owner's), and its limits are the caller's: the caller can make as many datasources with `copy()`/`newDatasource()`
anyway, so the database's own connection limits bound it.

Sites that create a **host-chosen** target for sandboxed code:
- A **creator proof** (`DatasourceCreatorProof`, as `HttpClientCreatorProof` is for HTTP): a config-independent token
  that trusted code creates and that `newDatasource(config)` / `newPool(config)` accept; the datasource is created with
  the proof creator's record as its chooser source.  The proof is a **capability**: whoever holds it can create a
  datasource for any target under its creator's record, so hosts keep it private and never lend it (lending a datasource,
  a pool or a snapshot is safe).  A proof constructed by sandboxed code captures the sandboxed record and is refused at
  open (tested).  The host passes the proof only a target that it chose: one that it resolved, or one that sandboxed
  code proposed and the host approved and holds in its own state, as a validated registration of a tenant's datasource
  (qore#8667, decided by David for Qorus #1688): the host creates the snapshot from its own registration only (it
  refuses unregistered and stale configurations and ones given in a request or message) and constructs the pool in the
  tenant's sandbox context, so that the tenant's destination policy governs every open.  Never a target that untrusted
  code chose at run time.
- The `Datasource` and `DatasourcePool` constructors that take a `DatasourceCreatorSnapshot` (qore#8539): a host's own
  subclass (Qorus's `QorusDatasourcePool`, with an event queue) cannot be made by `newPool()`, which creates only the
  base class; its constructor passes a snapshot of the host's proof to the base constructor, which creates the object
  as `DatasourceCreatorSnapshot::newDatasource()` does (the snapshot's record is the chooser source; the running code's
  policy manager governs the destinations).  A snapshot that sandboxed code made, directly or with its own proof, is
  refused at open whoever calls the constructor (`datasource-snapshot-constructors.qtest`).  The pool constructor takes
  `min`/`max` apart from the snapshot (they do not choose the target).  `DbDataProvider::DatasourceConnection::
  getCreatorSnapshot()` gives a subclass the connection's own snapshot (the record of the code that created or
  deserialized it, bound to `ds_urlh`, `NOTHING` once `ds_urlh` changed), so a host's pool of a registered connection
  keeps the registration-time chooser without a proof that would re-attest a configuration
  (`datasource-connection-snapshot.qtest`).  The snapshot is transient: a connection deserialized in another process
  takes a snapshot of the deserializing code.
- `sqlutil_new_ds()` fed by the host's credential resolver (`SqlUtil.qm`): the resolver's proof is created when trusted
  code registers it (`ds_resolve_proof`; `checkSharedRegistrationOf()` guards registration), kept in the module's
  private state and used only by `sqlutil_resolve_ds()` for the resolver's own result, behind the existing
  `callerMayReceiveHostSecrets()` gate.  The docs state that a resolver must be authoritative for the target: the
  masked hash that it is given comes from deserialized, caller-controlled data (masking hides only credentials), so a
  pass-through resolver would connect host credentials to a caller-chosen host.
- `DataProvider.qc` `checkSymbol()` with a provider module (`DatasourceProvider.qm`, qore#8361): provider modules are
  loaded lazily in the calling code's context, so a datasource that library code creates there for a sandboxed caller
  records that caller, and a proof created then would record it too.  The proof comes from the host instead: the
  DatasourceProvider module creates it when it is initialized (`DatasourceProviderProgramLoader::proof`, a
  `private:internal` static member, never returned), with its trusted build capability: module initialization runs
  behind the module initialization barrier, which no sandbox governs, also when sandboxed code loads the module first
  (tested), so the proof is the library's own whoever loads it; what keeps the bound target the host's is the binding
  condition below, which sandboxed code cannot influence (the module list read at startup, the process-wide module
  path).  `get_ds_string_ex()` returns
  `hash<DatasourceStringInfo>` (`ds`, `*DatasourceCreatorSnapshot snapshot`): the snapshot is a `DatasourceCreatorSnapshot` that the proof
  makes with `DatasourceCreatorProof::newSnapshot()` (the snapshot gets the proof's record instead of the running
  code's), which creates datasources only for its configuration and shows none; it is given only for an identifier
  without a driver that a module resolved that `QORE_DATASOURCE_PROVIDERS` named by its module name at startup (the
  trusted loader's `modules`) and that is library code (the trusted build refuses any other), when the module
  declares that its targets are the host's choice (`get_mod_host_targets()` returning `True`, checked fail-closed as
  `get_mod_caller_scoped()`: being caller-scoped promises only that the caller may use and read a datasource, not that
  the host chose its target, so it is a declaration of its own), and never for code restricted from the `DATABASE`
  domain (`isCallerRestricted(DOM_DATABASE)`, as the #8320 rule for library code acting for such callers).
  `DataProvider::checkSymbol()` creates its datasource with the snapshot.  A module that declares host targets must be
  authoritative for them (documented as a warning): the bound target is whatever the module returns for the caller's
  identifier.  Tested with the real `checkSymbol()` path in
  `examples/test/module-cpp-api/datasource-sandbox-targets/datasource-raw-provider.qtest`: a host-initialized module
  (the snapshot opens under a denying sandbox, the string does not; no snapshot for a driver string that a module
  resolves, a module configured by its path, a caller-scoped module without the declaration, or a
  `PO_NO_DATABASE` caller; a module configured by its name that is not library code is not used) and a module that sandboxed code loads first (the same results).

Sites that take a target chosen by the sandboxed code are refused, as intended: `AbstractDatabase::getDatabase(string|
hash)`, `AbstractTable::getTable(string|hash)`, `DbDataProviderBase::getDatasource(string)` (the DSN case).  SqlUtil's
`check_caller_database()` is unchanged (its connection-name and resolver branches return host-chosen datasources);
`check_caller_raw_datasource()` is called where the caller's own configuration is used (`getDatabase()`/`getTable()`
with a string or hash, and the deserialized configuration), and `DatasourceConnection::checkCreator()` and
`DbDataProviderBase` check `isRawDatasourceCreationAllowed()`, for an early, clearer error; the open-time check is the
boundary.  `AbstractConnection::getCreatorRestrictions()` is unchanged: its default domains include DATABASE for every
connection type, so a raw check there would refuse HTTP and other connections.

### Set-time refusal (deterministic errors)

When `isRawDatasourceCreationAllowed()` is false for the calling code, the target setters refuse at set time with
`DATASOURCE-ACCESS-DENIED`: the value setters, the destination options, and every option of a driver that does not
declare `DBI_CAP_DESTINATION_OPTIONS`.  The set-time check uses the same classification as the open
check, `qore_dbi_private::isDestinationOption()` with the option table of the datasource's own driver, so
a harmless option of a declaring driver is accepted at set time and at open alike; tested per class (a declaring
driver's harmless option accepted, a declared destination option refused, any option of an undeclared driver refused).  Without it, an option set on an open connection is applied by
the driver at once and the refusal shows only when a lost connection is reopened, which is nondeterministic.  The
open-time check stays the boundary.  The fail-closed rule for undeclared drivers stays as qore#8343 delivered it; the
first-party drivers declare "none" with `DBI_CAP_DESTINATION_OPTIONS` (qore#8346: pgsql, mysql, oracle, sybase,
sqlite3; odbc and jni declare `conn` and `url`/`classpath`), so harmless options stay usable on lent datasources.

### Host APIs that create datasources lazily

A host callback or host API that creates a datasource or pool lazily on a sandboxed caller's first request (a
`datasource_lookup` closure, a pool getter) records what a policy check of that code would see, which is the sandboxed
caller's sandbox (the policy walk takes the first manager walking out through caller Programs) and its DATABASE
domains: such a datasource is refused at open.  The docs (`sandbox_raw_datasource_host_duties` in
`222_sandboxing.dox.tmpl`, `DbDataProviderBase::setDatasourceLookup()`) tell hosts to create such datasources
beforehand, through a creator proof or snapshot made beforehand, or as trusted code under a policy barrier
(`callWithSystemPolicy()`, `createSystemPolicyCall()`), which deliberately lends the host's trust (tested in
`datasource-raw-policy-paths.qtest`); datasources created eagerly by host code, pool
connections (the pool's record) and snapshot datasources are not affected.  For `PO_NO_DATABASE` without a sandbox,
the caller's domains count for library code that it calls, as for every functional domain
(`SandboxManager::isCallerRestricted()`); host code of the host's own Program that restricted code calls back runs
as its own Program (the release-note compatibility item covers the library code).

### Driver modules and other routes to a database

- The DBI drivers connect only when a `Datasource` opens: covered by the open check, including their destination
  options once declared (module-odbc and module-jni declare `conn` and `url`: module PRs; until then, fail closed counts
  every option setter).  A binary module that creates a datasource through the C++ API records its calling code as the
  creator.
- Code that reaches a database without a `Datasource` (JDBC from Java code, Python database APIs) is an uncontrolled
  API: refused by the uncontrolled-API policy, and a manager that allows uncontrolled APIs and restricts neither files
  nor the network allows raw datasources effectively (above).
- REST/HTTP database services are network I/O, governed by the network policy.

### Composition and interaction

- Several governing sandboxes: each counted chooser's managers are resolved as for the network check; the open is
  refused if any denies (AND), mirroring `getUncontrolledApiPolicy()` (an empty composition denies).
- Independent of the network policy: an allowed target is still checked against the destination policies.
- qore#8287 phase 1: once `PO_NO_DATABASE` leaves the Qorus sandbox options, the #8287 import check no longer refuses
  database modules to sandboxed interfaces; this policy is the runtime boundary.

### Liveness and trust

A record made with no policy manager (code under `callWithSystemPolicy()`, threads without Qore thread data, code that
ran before `Program::setSandboxManager()`) is trusted for good, and a record keeps the manager it captured if the host
later replaces a Program's manager, as for the network rule: the docs tell hosts to attach the sandbox before any code
of the Program runs, and that a system-policy barrier deliberately lends trust.
`Datasource::setPendingConnectionValues()` (C++) merges the source's choosers without recording the C++ caller
(documented).

### Feature detection

- `Option::HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (`lib/qc_option.qpp`) and the parse define of the same name; Qorus tests
  `HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (winnah's draft uses the placeholder `QORE_HAVE_SANDBOX_RAW_DATASOURCE_POLICY`).
- `_QORE_HAS_SANDBOX_RAW_DATASOURCE_POLICY` and `QDBI_OPT_DESTINATION` (with `_QORE_HAS_DBI_OPT_DESTINATION`) for C++
  modules.
- `Option::HAVE_DATASOURCE_SNAPSHOT_CONSTRUCTORS` (`lib/qc_option.qpp`) and the parse define of the same name: the
  `Datasource` and `DatasourcePool` constructors that take a `DatasourceCreatorSnapshot`, and
  `DatasourceConnection::getCreatorSnapshot()` (qore#8539); Qorus guards its host datasource subclasses with it.

### Docs and tests

- `doxygen/lang/222_sandboxing.dox.tmpl` (`sandbox_datasource_connect_choosers`, `sandbox_raw_datasources`,
  `sandbox_raw_datasource_host_duties`: the policy, copies, snapshots, proofs, destination options, the host's duties,
  liveness), the reference docs of the setter, the new `AbstractDatasource` methods, the DBI driver docs
  (`QDBI_OPT_DESTINATION`, the connect rule), and a compatibility note for the `PO_NO_DATABASE` refusal at open.
- Tests in `examples/test/module-cpp-api/datasource-sandbox-targets/` and `datasource-sandbox-targets-qlib/`: the
  constructors, deserialization, value setters and destination options (declaring and undeclared drivers), copies,
  lent datasources, pools and `db://` connections, pool growth after a deny with open connections kept, a policy
  denied after creation, composition, nesting, confinement, threads, host closures with and without a barrier, proofs
  and snapshots, `PO_NO_DATABASE`, the open-time and set-time parity, the stored and effective settings, the qlib sites
  and the real `DataProvider::checkSymbol()` path.
