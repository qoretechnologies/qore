# Shared-Object Write Gate for Functional-Domain-Restricted Programs (qore#9015)

## 1. Scope and Semantics

The shared-object write gate (`WG_SHARED`, `SHARED-OBJECT-ERROR`) applies to code restricted in **any functional
domain** (`QDOM_ALL & ~POSITIVE_OPTIONS & ~QDOM_IN_MODULE`, via `qore_caller_is_restricted_for_shared_objects()`),
not only to sandboxed Programs (`qore_caller_is_restricted()`).

This prevents an unsandboxed Program with a functional-domain parse option (for example `PO_NO_PROCESS_CONTROL`,
`PO_NO_FILESYSTEM`, `PO_NO_NETWORK`, `PO_NO_DATABASE`, or `PO_NO_GUI`) from directly mutating, adding or removing
members on, or deleting host or library objects published across Programs (`SandboxManager::shareObject()` /
`freezePublishedObjects()`).

### One Rule: The Gate Asks Who Writes

- **Sandboxed callers** (`qore_caller_is_restricted()` / `!qore_thread_sandbox_allows_uncontrolled_apis(false)`) keep
  the existing caller-based sandbox rules (fails closed).
- **Unsandboxed functional-domain-restricted Programs** follow a single writer-frame rule:
  1. **Writer frame:** `qore_current_frame_program(td)` resolves the Program of the currently executing frame
     (`override_pgm` if a module override is active, else `code_pgm` for foreign code running in another Program, else
     `current_pgm`). A write whose own frame is in a library (module) Program (`qore_program_is_module_inline(pgm)`)
     stays allowed regardless of who called it, including during module initialization. **Limit:** a library decides
     through its methods what its callers may change.
  2. **Own objects:** `qore_object_private::creator_pgm_id` (`qore_program_id_t`, set once at construction time via
     `qore_current_frame_domain_restricted_pgm_id()`) records the exact Program ID of an unsandboxed
     functional-domain-restricted Program that created the object, or `0` for host code, sandboxed code, and module
     Programs (an object created by a module's Program belongs to no caller). A write in a functional-domain-restricted
     frame is refused unless `creator_pgm_id` matches that exact Program's ID. An object created by a library module on
     first use therefore has `creator_pgm_id == 0` regardless of whether host or restricted code triggered the first
     use, and an object created by one restricted Program cannot be mutated by a different restricted Program.

## 2. Fit with `#9701` (Bit 128) and Sandboxed-Only Isolation Rules

- **`write_gate` layout (`include/qore/intern/QoreObjectIntern.h`):** `write_gate` is a `uint8_t` with bits
  `WG_SHARED` (1), `WG_WATCHED` (2), `WG_PROCESS_CONSTANT` (4), `WG_REGISTERED` (8),
  `WG_REGISTERED_PENDING` (16), `WG_LOGGER_PUBLISHED` (32), and `WG_VOUCHED` (64). Bit **128** remains free for
  `#9701` (lent-connection public-member write gate). `#9015` uses the existing `WG_SHARED` (bit 1) only — 0 new
  bits and 0 overlap with `#9701`.
- **Sandboxed-only gates remain unchanged:** Multi-tenant isolation gates — `#9701` (lent-connection public-member
  writes), `WG_REGISTERED` (process-wide registration value checks in `registeredCallerDecision()`),
  `QoreSerializable` (`#7673` read/privacy isolation), and `qore_caller_creates_shared_objects()` (used by
  `QC_LazySharedMap`, `QC_LazySharedValue`, `modules/dataframe`, and `modules/ml` for zero-copy buffer ownership) —
  remain sandboxed/governed-only.

## 3. Shared-Object Gate and Scope Sites

|!Site|!Location|!Predicate|!Notes
|`checkSharedRuleIntern()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|Covers member writes, additions, removals, deletes (`checkSharedChangeIntern`, `checkSharedLValueChangeIntern`, `checkSharedMemberRemovalIntern`)
|`registeredCallerDecision()`|`lib/QoreObject.cpp`|`qore_caller_is_restricted()`|Kept sandbox-only so unsandboxed PO-restricted callers do not get `SANDBOX-REGISTRATION-ERROR`; host shared objects fall through to `checkSharedRuleIntern()` and raise `SHARED-OBJECT-ERROR`
|`checkSharedMethodChange()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|Builtin C++ method mutations (`qore_check_shared_object_change()`)
|`checkSharedUpdateChange()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|Update-scope-exempt C++ mutations (`qore_check_shared_object_update()`)
|`checkSharedSubmitChange()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|Work submission in own-Program update scope (`qore_check_shared_object_submit()`)
|`checkSharedOwnerChange()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|`checkObjectOwnedByCaller()` shared check
|`checkSharedCopy()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()`|Refuses copy of shared object without Qore `copy()` method
|`checkSharedCallback()`|`lib/QoreObject.cpp`|`isCallerRestrictedForShared()` / `!qore_program_is_restricted_for_shared_scope(code_pgm)`|Refuses untrusted callbacks on shared objects while allowing unsandboxed module closures
|`checkOpenSharedUpdateScope()`|`lib/QoreObject.cpp`|`qore_program_is_restricted_for_shared_scope(scope_pgm)`|PO-restricted non-module Programs cannot open an update scope; unsandboxed modules stay allowed (same rule as direct writes)
|`runSharedUpdate()`|`lib/QoreObject.cpp`|`qore_program_is_restricted(own_pgm)` / `qore_program_is_restricted_for_shared_scope(run_pgm)`|Refuses sandboxed `own_pgm` (`#7737`) and PO-restricted non-module `run_pgm` while allowing unsandboxed module methods to update caches on subclasses of a PO-restricted Program
|`qore_caller_may_share_objects()`|`lib/QoreObject.cpp`|`qore_caller_is_restricted_for_shared_objects()`|Refuses direct `shareObject()` from PO-restricted frames while letting user modules share objects they build
|`qore_shared_object_caller_desc()`|`lib/QoreObject.cpp`|`qore_caller_is_restricted()` vs. functional-domain restriction|Emits `"code that is sandboxed or acts for sandboxed code"` for sandboxed callers and `"code that is restricted in a functional domain"` for unsandboxed PO-restricted callers
|`qore_thread_sandboxed_entered_since(marker)`|`lib/thread.cpp`|`qore_program_is_restricted_for_shared_scope(pgm)`|Prevents a PO-restricted non-module callback called inside an update scope from mutating the shared object while keeping unsandboxed module frames allowed; `QoreEnteredCode::GOVERNED` unchanged; process control under a grant asks with `QoreEnteredCode::RESTRICTED`, which does not count such a Program
|`qore_scope_note_restricted_entry()`|`lib/thread.cpp`|`qore_program_is_restricted_for_shared_scope(pgm)`|Tracks PO-restricted non-module entry for `qore_thread_restricted_entered_since()` (`inProgramUpdateScope()`)

### Builtin Methods That the Rule Reaches

A builtin method is refused only if it calls one of the checks above. These do:

- `Logger` and its appenders: the setters (level, additivity, parent, appenders, filters, layout, pattern, file name),
  `open()`, `close()`, `rotate()` and `processEvent()`, unless the appender's own code runs them in an update scope.
  Logging through a shared logger is no change of it, and stays allowed.
- `LoggerAppenderQueue`: `process()`, and `getEvent()` for its subclasses. The call is refused before an event is taken,
  so the event stays queued for code that may process it.
- `ThreadPool`: `stop()`, `stopWait()`, the setters of the task callbacks, and `submit()` outside an update scope of the
  pool's own Program.
- `DataFrame`: adding, dropping and renaming a column.
- the classes of the `ml` module: fitting and updating a model or transformer, and the calls that change the state of
  the ONNX classes (bindings, run options, statistics, leases).

`Queue`, `Channel` and `TreeMap` are not among them. Their methods that change the object (`Queue::clear()`,
`Channel::close()`, `TreeMap::put()`, `TreeMap::take()`) ask only `registeredCallerDecision()`, which refuses sandboxed
callers, and passing values through a queue or channel is its use. An unsandboxed Program with restricting parse options
therefore uses a shared `Queue`, `Channel` or `TreeMap` as unrestricted code does
(`examples/test/qore/security/shared-object-write-domains.qtest`).

## 4. Cost

|!Path|!Overhead
|Member write on unshared object (`(write_gate & WG_MEMBER_WRITE) == 0`)|0 instructions (unchanged fast path)
|`sizeof(qore_object_private)`|+8 bytes (`qore_program_id_t creator_pgm_id` records the exact creating Program ID, or `0` for host/module objects)
|`write_gate` bits used|0 new bits (7/8 used; bit 128 remains free for `#9701`)
|Object construction when no restricted Program exists (`qore_program_restrictions_seen == 0`)|1 relaxed atomic load (already performed on the path)
|Member write on `WG_SHARED` object by unrestricted host code|+1 TLS load + bitwise AND on the cold shared-object path
|`set_thread_current_pgm()` / foreign code entry when no update scope is open|0 instructions (`__builtin_expect(td->shared_update_scopes != 0, 0)`)
|`set_thread_current_pgm()` while an update scope is open|+1 bitmask check (`pgm->getParseOptions() & restricting`)
