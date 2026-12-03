# Sandbox raw datasource policy (qore#8320)

Copyright (C) 2026 Qore Technologies, s.r.o.

Status: **design v3** (David chose option (a) of qore#8320 on 2026-12-02; v1 reviewed by spinster/qore, CHANGES
REQUESTED, findings 1-8 addressed in v2; v2 re-reviewed, APPROVE WITH CHANGES, items 1-6 addressed in v3; v3 APPROVE
WITH CONDITIONS C1 and C2, folded in below).  Step 1
(the destination options, qore#8343) is delivered to batch CS, with the first-party drivers' declarations in qore#8346.

## Need

Qorus drops `PO_NO_NETWORK | PO_NO_DATABASE` from its sandbox parse options (qorus#1519), so that sandboxed interfaces
can import the qlib modules that use those domains (a prerequisite of qore#8287).  Qorus keeps its contract (#856):
sandboxed code may **use** the datasources and pools that its host or group provides, but may **not** connect to a
target of its own (a DSN, a connection string, an option hash, a setter or an option that changes the target of a
datasource it was given).  Today the only Qore-side guard is the caller's `PO_NO_DATABASE`
(`SandboxManager::isCallerRestricted(DOM_DATABASE)` in SqlUtil, DbDataProvider and ConnectionProvider), which the
parse-option change removes.  Qorus needs a guard that does not depend on the parse options, and a constant to detect
it, so that #1519 is enabled only on an SDK that has it.

Qore 3.0 is the first version with `SandboxManager` (no released version has it), so the defaults below need no
compatibility note beyond the 3.0 sandbox docs.

## What exists already

A datasource records **the code that chose its connection** (qore#6142, #7910): `qore_ds_option_setter` records
(`include/qore/intern/qore_ds_private.h`) for its creators (`qore_ds_make_creators()`) and for the setter of each
connection value (`ManagedDatasource::setPending*()`, `param_setter[QDCP_*]`), each holding the policy manager of the
sandbox that governed that code (read live; fail closed).  `Datasource::open()` (`lib/Datasource.cpp`) →
`checkConnectTargets()` walks them (`getConnectChoosersIntern()`) and applies their network and filesystem policies to
the destinations the driver reports.  Every core open goes through `Datasource::open()` (the only driver open call is
`qore_dbi_private::init()`); a pool's connections are opened with the pool's records
(`DatasourceConfig::get()`/`createPoolConnection()`), and copies keep the value setters (`getCopySnapshot()`).

Gaps found by the review, which this design closes:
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
- `bool getRawDatasourcePolicy()`: the **effective** policy: true if the manager allows raw datasources **or** allows
  uncontrolled APIs (which reach any database through JDBC or Python, so a raw denial would be incoherent there:
  review finding 5).  For a composition, true only if every member's effective policy is true and there is at least one
  member (as `getUncontrolledApiPolicy()`).  `getConfiguration()` reports the stored setting
  (`raw_datasource_policy`) and the effective one is documented.
- `static bool isRawDatasourceCreationAllowed()`: whether the calling code may choose a datasource target: every
  sandbox that governs it (as `isUncontrolledApiAllowed()` resolves them, including the sandbox of the objects whose
  methods are on the call stack) has an effective allow, **and** the calling code is not restricted by
  `PO_NO_DATABASE` (open question 5 of v1, agreed).
- `SandboxConfigInfo.raw_datasource_policy`, `getConfiguration()` and `copy()` carry the **stored** setting, never the
  effective one, so that a manager that allows uncontrolled APIs and denies raw datasources copies as denying them, and
  stays so when the copy's uncontrolled policy is denied (re-review item 6; tested).
- C++: a `std::atomic<bool>` beside `uncontrolled_api_allowed` in `qore_fs_security_private` (no ABI change), with
  `getRawDatasourcePolicy()`/`setRawDatasourcePolicy()` on `QoreSandboxManager`.

**Default: deny** (agreed), as for the filesystem, network and uncontrolled-API policies of a new manager.  Managers
that Qore builds internally set it explicitly: the confinement manager of `callWithFilesystemRoot()` (which sets only
the uncontrolled policy today) allows raw datasources, so trusted code inside a confinement keeps them (finding 5).
`restricts()`, `trustsUncontrolledApis()` and the trusted-sandbox examples are unchanged: a manager that allows
uncontrolled APIs allows raw datasources effectively, and one that denies them is already restricted.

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

The **copiers** are kept apart and are not counted by the raw check (below).

### Enforcement: at open (one choke point)

In `Datasource::open()`, with the chooser walk of `checkConnectTargets()` and before the driver is called: if the
effective raw policy of the recorded manager of **any** counted chooser denies, or a counted chooser's recorded
`caller_domains` include DATABASE (so that the boundary agrees with `isRawDatasourceCreationAllowed()` for hosts that
keep `PO_NO_DATABASE`), the open raises **`DATASOURCE-ACCESS-DENIED`** (open question 4: a new code in the
`*-ACCESS-DENIED` family that callers already classify; `SANDBOX-ACCESS-ERROR` stays for sandbox API misuse).  The
message names the chooser ("the creator", "the setter of the user name", "the setter of option 'conn'") and never the
target or credentials.

This covers every constructor (C++ and Qore, string, hash and driver forms, a DSN in the driver argument),
deserialization (the deserializing code is the creator), the value setters, destination options,
`setPendingConnectionValues()` and the connections a pool grows.  Because the managers are read live, a policy denied
after creation applies at the next `open()`.

DBI rule (documented, finding 7): a driver connects only from its open function (and its own reconnect of an open
connection, which reuses the values and targets already checked); it must not connect from an option setter on an open
connection.  No current driver does; the DBI docs say so.

### Copies: a separate `copiers` list

`copy()`, the C++ copy constructors and `DatasourceConfig`'s copy no longer merge the copier into the creators: the
creators are copied **unchanged**, and the copier is appended to a separate `copiers` list (with its own records).  The
network/filesystem check counts creators, copiers, value setters and destination-option setters (as today, plus
qore#8343); the raw check counts all of them **except the copiers**.  A copy repeats its original's target, chosen by
the original's choosers, so sandboxed code may copy a datasource it was lent; and a target that sandboxed code chose
itself stays its own after a copy (create, copy, open is refused: the original creator record is kept; finding 2).

### Creator snapshots

`DatasourceCreatorSnapshot` (used by `DatasourceConnection` for every connection of a lent `db://` connection, by
`pingImpl()` and `AbstractConnection::get()`/`getLentTargetSource()`) captures its creator's **record** (the policy
manager and domains of the code that created the snapshot) when it is created, not only its domains.  **Every** record
that `newDatasource()` makes while it constructs the datasource carries the snapshot creator's manager as its
raw-policy manager: the creator, the setters of the connection values (`setPendingUsername()` and the others, which the
constructor calls) and the setters of the options (`setOptionInit()`), as the domains override does today (re-review
item 1).  The record is passed **explicitly** into that one construction (a constructor argument of the internal
`Datasource`/`ManagedDatasource` path that `newDatasource()` uses), not through a thread-local, so that no other
datasource created on the thread meanwhile (a driver load, nested code) inherits it.  The network/filesystem check keeps
the running code's manager for those records (the borrower's network policy still applies to the destinations), so
each record carries both: the raw-policy manager (the snapshot creator's) and the destination-policy manager (the
running code's).

Forging: sandboxed code can construct a snapshot, but it captures its own record and is refused; a subclass that calls
`takeCreatorSnapshot()` captures itself; a changed `ds_urlh` drops the snapshot (re-review item 8).

### Datasources from a lent datasource or pool

The qlib sites that build a helper connection from a datasource or pool they were given cannot use `copy()`, which keeps
the type: `SqlUtil.qm` `sqlutil_get_connection_ds()` (a pool from a Datasource), `SqlUtil/AbstractTable.qc` `exec_ds`,
`MysqlSqlUtil.qm` `seqds` and the view probe (a Datasource from an AbstractDatasource that may be a pool).  New API:
`AbstractDatasource::newDatasource()` and `AbstractDatasource::newPool(int min, int max)`: a new `Datasource` or
`DatasourcePool` with **everything a copy carries** (re-review item 4): the pending connection values and their
setters and the options with **every** option setter (`getCopySnapshot()`, `opt_setters` wholesale, as `copy()`
does), and the creators unchanged; from a pool source, `DatasourceConfig`'s values, `opt_setter` and creators.  The
caller is added to `copiers`.  So a target that the sandboxed code chose (its creator record, or its value or option
setter, also for an undeclared driver's option) is carried and still refused.  The four sites use it instead of
`getConfigHash()`.

Sites that create a **host-chosen** target in sandboxed context (re-review item 3):
- A **creator proof** (`DatasourceCreatorProof`, as `HttpClientCreatorProof` is for HTTP): a config-independent token
  that trusted code creates and that `DatasourceCreatorProof::newDatasource(config)` / `newPool(config)` accept; the
  datasource is created with the proof creator's record as its raw-policy record (as for a snapshot).
- `sqlutil_new_ds()` fed by the host's credential resolver (`SqlUtil.qm`): the resolver is registered by trusted code,
  which supplies a proof with the registration (`checkSharedRegistrationOf()` already guards registration).  The proof
  is used only behind the existing `callerMayReceiveHostSecrets()` gate, and the docs state that a resolver must be
  authoritative for the target: the masked hash that it is given comes from deserialized, caller-controlled data
  (masking hides only credentials), so a pass-through resolver with a trusted proof would connect host credentials to a
  caller-chosen host.
- `DataProvider.qc` (~2521) with a provider module (`DatasourceProvider.qm`): provider modules have no registration step
  (they are loaded lazily from `ENV` by `load_provider()` in the calling code's context), so the proof cannot come from
  registration.  New API `get_ds_string_ex()` returns the resolved string with its provenance as a **bound result**
  (condition C1): an object holding the one resolved string, whose `newDatasource()`/`newPool()` take **no**
  configuration, issued only when a provider module actually resolved the name (never for a string that already has a
  driver, which `get_ds_string()` returns unchanged).  It never hands out a config-independent proof: sandboxed code that
  receives the bound result cannot create a datasource for another target with it (tested).  The resolution is trusted
  because the provider set is host-configured (`QORE_DATASOURCE_PROVIDERS` in the environment of the process, and the
  provider modules in the module path), not because module code ran: the bound result is issued only when the provider
  set comes from the process environment as read at startup and the module was found in the process-wide module path
  (library code, qore#8287); a provider that sandboxed code can choose or inject (an environment it changed, a module path
  of its own, a provider loaded from a caller-supplied name) gets no bound result, and the datasource is created under
  the caller.  A raw DSN passed as a "name" stays refused.
- The proof is a **capability** (as `HttpClientCreatorProof` is): whoever holds it can create a datasource for any
  target under its creator's raw-policy record.  It is documented as something hosts must never lend; the SqlUtil
  resolver's proof stays in the module's private state, used only inside `sqlutil_new_ds()` for the resolver's own
  result, and is never returned or passed to caller code (condition C1).  A proof constructed by sandboxed code captures
  the sandboxed record and is refused at open (tested).

Sites that take a target chosen by the sandboxed code are refused, as intended: `AbstractDatabase::getDatabase(string|
hash)`, `AbstractTable::getTable(string|hash)`, `DbDataProviderBase::getDatasource(string)` (the DSN case).  Their early
checks (`check_caller_database()`, `DbDataProviderBase.qc`, `DatasourceConnection::checkCreator()`,
`AbstractConnection::getCreatorRestrictions()` for the DATABASE bit) add `!SandboxManager::isRawDatasourceCreationAllowed()`
for an early, clearer error; the open-time check is the boundary.

### Set-time refusal (deterministic errors)

When `isRawDatasourceCreationAllowed()` is false for the calling code, the target setters refuse at set time with
`DATASOURCE-ACCESS-DENIED`: the value setters, the destination options, and every option of a driver that does not
declare `DBI_CAP_DESTINATION_OPTIONS` (re-review item 2).  The set-time check uses the same classification as the open
check, `qore_dbi_private::isDestinationOption()` with the option table of the datasource's own driver (condition C2), so
a harmless option of a declaring driver is accepted at set time and at open alike; tested per class (a declaring
driver's harmless option accepted, a declared destination option refused, any option of an undeclared driver refused).  Without it, an option set on an open connection is applied by
the driver at once and the refusal shows only when a lost connection is reopened, which is nondeterministic.  The
open-time check stays the boundary.  The fail-closed rule for undeclared drivers stays as qore#8343 delivered it; the
first-party drivers declare "none" with `DBI_CAP_DESTINATION_OPTIONS` (qore#8346: pgsql, mysql, oracle, sybase,
sqlite3; odbc and jni declare `conn` and `url`/`classpath`), so harmless options stay usable on lent datasources.

### Host APIs that create datasources lazily (re-review item 5)

A host callback or host API that creates a datasource or pool lazily on a sandboxed caller's first request (a
`datasource_lookup` closure, a pool getter) records what a policy check of that code would see, which is the sandboxed
caller's sandbox (the policy walk takes the first manager walking out through caller Programs) and its DATABASE
domains: such a datasource is refused at open.  The docs require host APIs to create datasources under a barrier
(`SandboxManager::callWithSystemPolicy()`) or through a creator proof; datasources created eagerly by host code, pool
connections (the pool's record) and snapshot datasources are not affected.  This also changes behaviour for existing
`PO_NO_DATABASE` hosts that create datasources lazily (the recorded domains are checked nowhere today): documented, and
tested with a host closure called from sandboxed code, with and without a barrier.

### Driver modules and other routes to a database

- The DBI drivers connect only when a `Datasource` opens: covered by the open check, including their destination
  options once declared (module-odbc and module-jni declare `conn` and `url`: module PRs; until then, fail closed counts
  every option setter).  A binary module that creates a datasource through the C++ API records its calling code as the
  creator.
- Code that reaches a database without a `Datasource` (JDBC from Java code, Python database APIs) is an uncontrolled
  API: refused by the uncontrolled-API policy, and a manager that allows uncontrolled APIs allows raw datasources
  effectively (above).
- REST/HTTP database services are network I/O, governed by the network policy.

### Composition and interaction

- Several governing sandboxes: each counted chooser's managers are resolved as for the network check; the open is
  refused if any denies (AND), mirroring `getUncontrolledApiPolicy()` (an empty composition denies).
- Independent of the network policy: an allowed target is still checked against the destination policies.
- qore#8287 phase 1: once `PO_NO_DATABASE` leaves the Qorus sandbox options, the #8287 import check no longer refuses
  database modules to sandboxed interfaces; this policy is the runtime boundary.

### Liveness and trust (documented, finding 6)

A record made with no policy manager (code under `callWithSystemPolicy()`, threads without Qore thread data, code that
ran before `Program::setSandboxManager()`) is trusted for good, and a record keeps the manager it captured if the host
later replaces a Program's manager, as for the network rule: the docs tell hosts to attach the sandbox before any code
of the Program runs, and that a system-policy barrier deliberately lends trust.
`Datasource::setPendingConnectionValues()` (C++) merges the source's choosers without recording the C++ caller
(documented, finding 8).

### Feature detection

- `Option::HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (`lib/qc_option.qpp`) and the parse define of the same name; Qorus tests
  `HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (winnah's draft uses the placeholder `QORE_HAVE_SANDBOX_RAW_DATASOURCE_POLICY`).
- `_QORE_HAS_SANDBOX_RAW_DATASOURCE_POLICY` and `QDBI_OPT_DESTINATION` (with `_QORE_HAS_DBI_OPT_DESTINATION`) for C++
  modules.

### Docs and tests

- `doxygen/lang/222_sandboxing.dox.tmpl` (`sandbox_datasource_connect_choosers`: the policy, copies, snapshots,
  destination options, liveness), the reference docs of the setter, the new `AbstractDatasource` methods, the DBI
  driver docs (`QDBI_OPT_DESTINATION`, the connect rule).  No release note (3.0-only sandbox).
- Tests (fail-first where the behaviour exists today, negative cases throughout; additions of v3: a lent `db://`
  connection with user, password, database and options opens for sandboxed code; the set-time refusal; copy and
  getConfiguration of the stored setting; a host closure creating a datasource lazily with and without a barrier; a
  creator proof; `get_ds_string_ex()` provenance): sandboxed construction from string,
  hash and driver forms refused at open; deserialization; a lent trusted datasource and pool open, and their copies;
  create-copy-open by sandboxed code refused; a value setter or a destination option on a lent datasource makes the next
  open fail (with a test driver that declares a destination option, and one that declares none: fail closed); pool
  growth; a policy denied after creation; composition; confinement; `setUncontrolledApiPolicy(True)` implies raw;
  `setRawDatasourcePolicy(True)` refused to governed code; `PO_NO_DATABASE` refused at open; `DatasourceConnection`
  lent `db://` connection opens for sandboxed code; the qlib sites (credential resolver, `newDatasource()`/`newPool()`
  users) with sqlite3 where available; allow-all/no-sandbox unchanged; security dir x4, valgrind, R45.

## Plan

1. qore#8343 (delivered to CS with two fix-ups) and qore#8346 (module PRs); the `copiers` split comes with step 2.
2. The policy, the open check, snapshots, `AbstractDatasource::newDatasource()/newPool()`, the qlib sites, constants,
   docs, tests.
3. module-odbc and module-jni declare their destination options (module PRs; until merged, fail closed applies).

## Implementation notes (step 2)

Where the implementation differs from the text above, and why:

- **Copiers** are not a separate list: a copier is a record with `qore_ds_option_setter::isCopier()` set
  (`getCopier()`), kept in the creators.  `isEquivalent()` compares the flag, so a copier never replaces a creator of
  the same code (the merge keeps the original creators unchanged), and the destination check, the uncontrolled-API
  aggregate and the driver API (`QoreDatasourceConnectChoosers`) see the same entries as before; only the raw check
  skips copiers.  Same semantics, no second list to carry through every copy path.
- **The explicit snapshot record** is a per-datasource *chooser source* (`qore_ds_private::chooser_source`), set by
  `Datasource(DBIDriver*, DatasourceStatementHelper*, source)` and cleared (`clearChooserSource()`) before the new
  datasource is returned: the records that its creation makes (creator, value and option setters) take the domains and
  the raw-policy manager of the source; nothing else on the thread sees it.  This replaces the thread-local domains
  override (`QoreDatasourceCallerDomainsHelper`, removed).  `DatasourceCreatorSnapshot` keeps the creator's record
  instead of its domains, and creates the datasource directly (`ds_create_from_hash()`/`ds_create_from_conf()`), not
  through the Qore constructor.
- **Records** carry `raw_policy` (referenced; the running code's manager, or the source's) and `allows_raw` (captured,
  for code with no manager).  `allowsRawDatasources()` is false for `caller_domains` with DATABASE.
- **`newDatasource()`/`newPool()`** are methods of `Datasource` and `DatasourcePool`, with a base implementation in
  `AbstractDatasource` (from `getConfigHash()`, so the caller chooses) for other subclasses; they return
  `AbstractDatasource` (class initialization order).  A pool made from a datasource keeps a setter per value and per
  option (`DatasourceConfig::param_setters`/`opt_setters`).  A datasource from a datasource is `copy()`.
- **`AbstractConnection::getCreatorRestrictions()`** is unchanged: its default domains include DATABASE for every
  connection type, so a raw check there would refuse HTTP and other connections; `DatasourceConnection::checkCreator()`
  has the check instead.
- **SqlUtil**: `check_caller_database()` is unchanged (the connection-name and resolver branches return host-chosen
  datasources); `check_caller_raw_datasource()` is called where the caller's own configuration is used
  (`getDatabase()`/`getTable()` with a string or hash, and the deserialized configuration).  The resolver's proof is
  created at registration (`ds_resolve_proof`) and used only by `sqlutil_resolve_ds()`.
- **`get_ds_string_ex()`** (the provider-module bound result, qore#8361): library code that creates a proof while it
  serves a sandboxed caller records that caller (its sandbox governs the call), so the proof comes from the host: the
  DatasourceProvider module creates it when it is initialized (`DatasourceProviderProgramLoader::proof`, a
  `private:internal` static member, never returned), and only if it could create its trusted build capability, which
  no code that a restricting sandbox governs can; so a module initialized first by sandboxed code has no proof, and
  provider-resolved names stay the caller's choice there (fail closed).  The bound result is a
  `DatasourceCreatorSnapshot` that the proof makes with `DatasourceCreatorProof::newSnapshot()` (the snapshot gets the
  proof's record instead of the running code's): it creates datasources only for its configuration and shows none,
  and its private data is C++ state, which no Qore code can change.  `get_ds_string_ex()` returns
  `hash<DatasourceStringInfo>` (`ds`, `*object snapshot`); the snapshot is given only for an identifier without a
  driver that a module resolved that `QORE_DATASOURCE_PROVIDERS` named by its module name at startup (the trusted
  loader's `modules`) and that is library code (the trusted build refuses any other).  `DataProvider::checkSymbol()`
  creates its datasource with the snapshot.  A provider module whose targets are given to sandboxed code must be
  authoritative for them (documented as a warning): the bound target is whatever the module returns for the
  caller's identifier.  Tested by
  `examples/test/module-cpp-api/datasource-sandbox-targets/datasource-raw-provider.qtest`: host-initialized module
  (the snapshot opens under a denying sandbox, the string does not; no snapshot for a driver string or a module
  configured by its path) and sandbox-initialized module (no snapshot; the path fails closed as in #8320).
