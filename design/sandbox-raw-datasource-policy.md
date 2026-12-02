# Sandbox raw datasource policy (qore#8320)

Copyright (C) 2026 Qore Technologies, s.r.o.

Status: **design for review** (David chose option (a) of qore#8320 on 2026-12-02).

## Need

Qorus drops `PO_NO_NETWORK | PO_NO_DATABASE` from its sandbox parse options (qorus#1519), so that sandboxed interfaces
can import the qlib modules that use those domains (a prerequisite of qore#8287).  Qorus keeps its contract (#856):
sandboxed code may **use** the datasources and pools that its host or group provides, but may **not** connect to a
target of its own (a DSN, a connection string, an option hash, or a setter that changes the target of a datasource it
was given).  Today the only Qore-side guard for that is the caller's `PO_NO_DATABASE`
(`SandboxManager::isCallerRestricted(DOM_DATABASE)` in SqlUtil, DbDataProvider and ConnectionProvider), which the
parse-option change removes.  Qorus needs a guard that does not depend on the parse options, and a constant to detect
it, so that #1519 is enabled only on an SDK that has it.

## What exists already

A datasource records **the code that chose its connection** (qore#6142, #7910, `qore_ds_option_setter`,
`include/qore/intern/qore_ds_private.h`): its creators (`qore_ds_make_creators()`, merged on copy and kept by the
connections that a pool creates, `qore_ds_private::createPoolConnection()`), and the setter of each connection value
(`ManagedDatasource::setPending*()`, `Datasource::setOption()` for destination options).  Each record holds a
reference to the policy manager of the sandbox that governed that code when it chose, read **live** (it fails closed).
`Datasource::open()` → `checkConnectTargets()` already walks these choosers (`getInUseConnectChoosers()`) and applies
their network and filesystem policies to the destinations that the driver reports (`NETWORK-ACCESS-DENIED`).

So the creator rule that #8320 asks for ("objects created by trusted code and passed in are judged by their creator")
is already how a datasource judges its connection: what is missing is a policy that refuses **any** target chosen by
code whose sandbox denies raw datasources, whatever the destination.

## Design

### API

`SandboxManager` (`lib/QC_SandboxManager.qpp`, `QoreSandboxManager` in `include/qore/QoreSandboxManager.h`):

- `nothing setRawDatasourcePolicy(bool allow)`: whether the code that the sandbox governs may choose the target of a
  datasource connection (construct a `Datasource` or `DatasourcePool` from a driver and parameters, a connection string
  or an option hash; change its target with `setUserName()`, `setPassword()`, `setDBName()`, `setHostName()`,
  `setPort()` or a destination option of `setOption()`; deserialize one).  Allowing goes through
  `qore_sandbox_manager_check_change()` (as for the other policies, only the creator of the manager or trusted code
  may relax it); denying is always allowed.  Like `setUncontrolledApiPolicy()`, the setter takes a
  `QoreRestrictionChangeHelper`, as it changes whether code counts as restricted.
- `bool getRawDatasourcePolicy()`: the policy; for a composition, true only if every member allows it.
- `static bool isRawDatasourceCreationAllowed()`: whether the calling code (every sandbox that governs it, as
  `isUncontrolledApiAllowed()` resolves them, including the sandbox of the objects whose methods are on the call
  stack) may choose a datasource target; for the early checks of qlib code (below).
- `SandboxConfigInfo.raw_datasource_policy`, `getConfiguration()` and `copy()` carry it.
- The C++ state is a `std::atomic<bool>` beside `uncontrolled_api_allowed` in `qore_fs_security_private` (no ABI change
  of the public class), with `getRawDatasourcePolicy()`/`setRawDatasourcePolicy()` on `QoreSandboxManager`.

**Default: deny** (proposed), as for the filesystem, network and uncontrolled-API policies of a new manager: a database
driver connects through its own client library, which the sandbox's network policy sees only through the destinations
that the driver reports, so a raw target is I/O that a sandbox should grant explicitly.  A host whose sandboxed code
creates its own datasources calls `setRawDatasourcePolicy(True)`.  This is a compatibility change for such hosts (see
"Open questions").

### Enforcement: at open, by the choosers (one choke point)

In `Datasource::open()`, with the existing chooser walk of `checkConnectTargets()` (and before the driver is called):
if the policy manager of **any** chooser of the values in use denies raw datasources, the open raises
`SANDBOX-ACCESS-ERROR` ("the connection target of the datasource was chosen by code whose sandbox does not allow
raw datasource connections (SandboxManager::setRawDatasourcePolicy())"), naming which chooser (creator or the setter of
which value).  This one check covers every constructor (C++ and Qore), the string, hash and driver forms, the DSN in a
driver argument, deserialization (the deserializing code is the creator), the setters, `setPendingConnectionValues()`,
`DatasourceCreatorSnapshot::newDatasource()` (it records the snapshot's creator) and the connections a pool grows
(the pool's choosers, never the thread that grows it).  Because the records are read live, a policy denied after the
datasource was created applies at its next open.

A datasource that trusted code created and lends to sandboxed code opens: its choosers are trusted.  The sandboxed
code can use it (queries, transactions, `copy()`), but a setter that changes its target makes the sandboxed code a
chooser of that value, and the next open is refused.

### Copies

`copy()` (and the C++ copy constructors) merge the copier into the creators today.  A copy does not choose a target: it
repeats the original's.  For this policy only, the choosers that a copy adds are not counted: a chooser record gets a
`copied` flag (set for the copier added by `qore_ds_private` copy construction), which the raw-datasource check skips
and the network/filesystem destination check keeps counting as before.  So sandboxed code may copy a datasource it was
lent (the qlib code below does that for helper connections).

### qlib

- Re-creations of a lent datasource from its configuration (`new DatasourcePool(ds.getConfigHash())`,
  `new Datasource(ds.getConfigHash())`) make the calling code the creator of a new raw target and would be refused when
  library code does it for sandboxed code.  They become `copy()` where the type matches, or keep the source's
  choosers: `SqlUtil.qm` `sqlutil_get_connection_ds()` (~8718), `SqlUtil/AbstractTable.qc` `exec_ds` (~12980),
  `MysqlSqlUtil.qm` (~1556 `seqds`, ~1659 view probe).  (A new C++ API to create a pool from a datasource with its
  choosers, `DatasourcePool::fromDatasource()`-style, if a pool must be built from a lent `Datasource`.)
- Early, clearer errors where qlib already refuses a `PO_NO_DATABASE` caller, by adding
  `!SandboxManager::isRawDatasourceCreationAllowed()` to the condition: `SqlUtil.qm` `check_caller_database()` (~8643,
  used by `sqlutil_get_ds()` and the string/hash `getDatabase()`/`getTable()`), `DbDataProviderBase.qc`
  `getDatasource(string)` (~308, the DSN case only; names that the host's lookup resolves stay allowed),
  `DatasourceConnection.qc` `checkCreator()` (~309), `AbstractConnection.qc` `getCreatorRestrictions()` (~2410, the
  DATABASE bit of a connection whose domains include it), `DataProvider.qc` (~2521) and `DatasourceProvider.qm`
  `get_ds_string()` (~194) when the string returned is a raw DSN rather than a name the host resolved.  These are for
  the error text and for refusing before any work: the open-time check is the boundary.

### Driver modules and other routes to a database

- The DBI drivers (pgsql, mysql, oracle, sqlite3, odbc, freetds, the jni module's JDBC driver) connect only when a
  `Datasource` opens (`Datasource::open()` → the driver's open function): they are covered by the open-time check, and
  a binary module that creates a datasource through the C++ API (`Datasource`/`ManagedDatasource` constructors)
  records its calling code as the creator as Qore code does.
- Code that reaches a database without a `Datasource` (JDBC called directly from Java code through the jni module,
  Python database APIs through the python module) is an uncontrolled API: refused by the sandbox's uncontrolled-API
  policy (`setUncontrolledApiPolicy()`, deny by default), which this policy does not replace.
- The REST/HTTP clients of database services (cloud SQL APIs) are network I/O, governed by the network policy.

### Composition and interaction with other policies

- When several sandboxes govern the code that chose a target (stacked sandboxes, a composed manager, the sandbox of an
  object on the call stack), each chooser's recorded policy manager is resolved as for the network check, and the
  target is refused if any of them denies raw datasources (AND), as for the other policies.
- The policy is independent of the network policy: a target that the raw-datasource policy allows (a trusted creator,
  or a sandbox that allows raw datasources) is still checked against the network policy of its choosers by
  `checkConnectTargets()`.
- qore#8287 phase 1: with `PO_NO_DATABASE` removed from the Qorus sandbox options (qorus#1519), the import check of
  #8287 no longer refuses database modules (SqlUtil, DbDataProvider, ...) to sandboxed interfaces; this policy is the
  runtime boundary that keeps such code from connecting to targets of its own.  Code that still has `PO_NO_DATABASE` is
  refused raw datasources as before (the DATABASE-domain variants and caller checks stay), and
  `isRawDatasourceCreationAllowed()` is false for it (open question 5).

### Feature detection

- `Option::HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (`lib/qc_option.qpp`, as `HAVE_SANDBOX_CALL_GOVERNED_COMPOSED`): Qore
  code tests the constant or the parse define `HAVE_SANDBOX_RAW_DATASOURCE_POLICY` (`%ifdef`), which Option constants
  define automatically.  (winnah's Qorus draft uses the placeholder `QORE_HAVE_SANDBOX_RAW_DATASOURCE_POLICY`; the
  Qorus side should test `HAVE_SANDBOX_RAW_DATASOURCE_POLICY`.)
- `_QORE_HAS_SANDBOX_RAW_DATASOURCE_POLICY` in `include/qore/QoreSandboxManager.h` for C++ modules.

### Docs and tests

- `doxygen/lang/222_sandboxing.dox.tmpl` (`sandbox_datasource_connect_choosers` section: the new policy and the copy
  rule), the setter's reference docs, a `_new_features` release note.
- Tests (modelled on `module-cpp-api/datasource-connect-chooser/datasource-connect-chooser.qtest`,
  `qore/security/sandbox-uncontrolled-api-refusal.qtest`, `classes/SandboxManager/untrusted-changes.qtest`):
  sandboxed code constructing a Datasource/DatasourcePool from a string, hash and driver form is refused at open;
  deserialization; a lent trusted datasource opens and its `copy()` opens; a setter on a lent datasource makes the next
  open fail; pool growth under the policy; a policy denied after creation; composition (one member denies);
  `setRawDatasourcePolicy(True)` refused to governed code; `getConfiguration()`/`copy()`; the qlib paths (SqlUtil
  `getDatabase(string)`, DbDataProvider DSN, the getConfigHash re-creations converted to copies) with the sqlite3
  driver where available; all four execution modes and a qcc executable for the Qore-level checks.

## Open questions for review

1. **Default deny** (proposed) vs default allow (no compatibility change; Qorus sets deny).  Deny matches the other
   sandbox policies and is the safe default; it changes behaviour for hosts whose sandboxed code builds its own
   datasources today without `PO_NO_DATABASE`.
2. **Copies not counted** (proposed) for this policy only, via a `copied` flag on the chooser record.
3. The encoding setters (`setDBCharset()`, `setDBEncoding()`) and non-destination options are not choosers today; they
   do not change the target and stay outside the policy.
4. Error code `SANDBOX-ACCESS-ERROR` (the code of the other policy refusals) vs a new one.
5. Whether `isRawDatasourceCreationAllowed()` should also be false for a caller restricted by `PO_NO_DATABASE`
   (proposed: yes, so qlib needs one condition).
