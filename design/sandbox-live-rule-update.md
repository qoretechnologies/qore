# Changing the rules of a sandbox manager in use

Copyright (C) 2026 Qore Technologies, s.r.o.

The file-system and network rules of a `QoreSandboxManager` (`QoreFilesystemSecurityManager`,
`QoreNetworkSecurityManager`; lib/QoreSandboxManager.cpp) can be changed while the manager governs code that runs in
other threads, and while those threads check access against it (qore#8727).  A rule added to a manager in use governs
the next check of every object and thread that the manager governs, including sockets, network clients and files
created before the change, as every check reads the rules of the manager when it is made.

## Rule sets

The rules of a policy are a rule set, `QoreFilesystemRules` (allowed and denied paths, the sandbox root, the default
policy) or `QoreNetworkRules` (allowed host patterns, allowed and denied address ranges, allowed ports, the default
policy, the non-global IPv6 flag), held by the policy's private part through `std::atomic<const Rules*> rules`.  A
published set is never changed: the checks of the rules (`checkRules()`, `isDeniedAny()`, `isPortAllowed()`, ...) are
`const` members of the set.

- **Reads.** `priv->read()` returns a `QoreSandboxRulesRead<Rules>`, which enters a read section of the reclamation
  domain `QoreSandboxRulesReclaimer` (a `QoreEpochReclaimer`, include/qore/intern/QoreEpochReclaimer.h) and loads the
  current set with acquire ordering.  The set stays valid while the read object lives, also if a change replaces it,
  so a check applies one consistent set from its start to its end, and a check that began before a change completes
  with the rules from before it.  A check that reads several fields (`checkConnect()`, `checkBind()`,
  `checkHostname()`, `getConfiguration()`) takes one read object for all of them.  The read takes no lock.  No check
  enters a read section within another read of the same policy.
- **Changes.** `priv->change(F)` (`qore_sandbox_change_rules()`) allocates a `Retirement` first, then, under the
  policy's `rules_lock`, copies the current set, applies the change to the copy and publishes the copy with release
  ordering; after the lock is released, it retires the replaced set, which the reclaimer frees once no read section
  that could hold it is open.  A change that returns nonzero (an error raised in its exception sink) or throws
  (`std::bad_alloc`) publishes nothing.  Changes of one policy are serialized by `rules_lock`; checks never wait for
  them.
- **Atomic changes.** Each public method makes its whole change in one `change()` call, so a check sees all of it or
  none of it: `setSandboxRoot()` replaces the root and its allowed path rule together, `blockPrivateNetworks()` adds
  every range and sets the non-global IPv6 flag together, `blockLocalhost()` adds both ranges together, and `reset()`
  and `copyFrom()` replace the whole set (`copyFrom()` also copies the composition, so it is only for a manager that
  is not shared yet; `copy()` uses it on a new one).  As the sets are published in the order of the changes with release
  ordering and read with acquire ordering, a thread that saw a rule in one check sees every rule added before it in
  its later checks.
- **Copies.** `copyFrom()` reads the other policy's set into a local copy and ends that read before its own change,
  so it never holds a read of one policy while it takes the lock of another.

## Network fixture leases

A network fixture lease (`SandboxManager::leaseNetworkFixture()`, qore#8854) is a grant in the network rule set:
`QoreNetworkRules::leases` holds `std::shared_ptr<const QoreNetworkLeaseState>` (include/qore/intern/
QoreSandboxNetworkLease.h), each with one address (an IPv4-mapped IPv6 address stored as its IPv4 address,
`leaseAddr()`), port, protocol, deadline (steady clock), the process that granted it, the policy that
granted it (`owner`) and an atomic `revoked` flag.  A grant is added by a `change()` like any rule, so a check sees it
entirely or not at all; the rules themselves are never changed by a lease, which is why the configuration of the
manager does not report it.

- **Checks.** `checkConnect()` compares the address as given (through `leaseAddr()`, not the address that the rules
  judge) with the grants in the same read as the rules, before them; a grant allows only while
  `QoreNetworkLeaseState::isActive()`: not revoked, before its deadline and in the process that granted it, so a
  forked child honors none, also one with the process ID of its parent.  The clock and the process are read only once
  the address, port and protocol match, and the loop runs only for a set that holds grants.  `checkHostname()`
  compares a numeric host (`parseNumericAddr()`, the forms of `inet_pton()`) the same way; a host name is compared
  only through its resolved addresses.  `checkBind()` ignores leases.
- **Revocation.** `revoke()` sets the flag with acquire-release ordering; it applies at the next check of every holder
  of the state, as the state is shared, not copied, by the copies of the set and of the manager.  The lease object
  then removes its grant with a `change()`, a cleanup only, as a revoked grant allows nothing; the next grant drops
  the grants of ended leases as well, and a revocation of all leases (`revokeLeasesImpl()`) drops every grant.
- **Owner rule.** A manager made with `copy()` (`copyFrom()`) shares the grants of the other manager.  The grants that a
  manager revokes are only its own (`owner` is the manager's `QoreNetworkSecurityManager`): `revokeNetworkLeases()`,
  `reset()` and `copyFrom()` (which replaces the rules) revoke the grants that the manager granted and drop the others
  without revoking them, so a copy cannot end the leases of the manager that it was copied from.  If the new rule set
  of this revocation (`revokeLeasesImpl()`, shared by the three) cannot be allocated, every grant left in the current
  set is revoked, foreign ones included, so nothing that should end stays honored.
- **Lease objects.** A `SandboxNetworkLease` holds a reference to its manager and the shared state; the manager holds
  only the state, so there is no reference cycle.  Destroying the object revokes the lease.

## Light readers

Checks are frequent and changes rare, so the domain's tag (`QoreSandboxRulesReclaimTag`) enables light readers when
the process-wide barrier is available (`stack_walk_heavy_barrier`): a read section then has only a compiler barrier,
and the reclaimer issues `qore_process_heavy_barrier()` before it frees retired sets, as the replacements of the AOT
method dispatch cache do (include/qore/intern/QoreAOTMethodDispatchReclaim.h).

## Fallback

If the calling thread's record of the reclamation domain cannot be allocated, the `ReadGuard` is not entered; the read
then takes the policy's `rules_lock` for its lifetime, which keeps the set from being replaced, and so retired, while
it is read.  No check reads a policy within a read of the same policy, and no code changes a policy within a read of
it, so the lock is never taken twice by one thread.  The debug hook `QoreSandboxComposition::dbgHeldRuleRead()` reads
within its reads and changes the policy while it holds them; it refuses to run if its reads fall back to the lock.

## Cost of a change

A change copies the whole rule set, so adding n rules one at a time costs O(n²) copies of rules, and up to a batch of
replaced sets (`ReclaimBatch`, 32) can be pending at once before a reclamation pass frees them.  Rule sets are small
(tens of rules) and changed rarely, and checks, which run far more often, read without a lock or a copy.  A change
that changes nothing (`clearSandboxRoot()` without a root) makes no new set.

## fork()

The fork handler `sandbox_rules_reclaim` (`QFLR_LEAF`) holds the domain's lock across `fork()`
(`forkPrepare()`/`forkParent()`/`forkChild()`), so a child never inherits it locked.  The `rules_lock` of a policy is
not held across `fork()`: a child forked while another thread of the parent was in a change of a policy inherits that
lock held, and a change of that policy in the child waits forever, as do the other per-manager locks of a sandbox
manager (its `domain_lock`).  Checks in the child are not affected unless their thread's record cannot be
allocated, as only the fallback read takes the lock.

## What is not covered

The composition of a manager (`qore_fs_security_private::composition`, `qore_net_security_private::composition`) is
set only before the manager is shared, and is not part of the rule sets.  The other settings of a sandbox manager
(resource limits, API policies, module paths) have their own synchronization.

## Tests

examples/test/qore/classes/SandboxManager/network-fixture-lease.qtest: the leases (one fixture only, IPv6, the forms
that embed an address, binds, UDP, compositions, copies and the owner rule, several leases of one fixture, another
manager, rule changes during a lease compared with a manager given the same changes without one, the non-global IPv6
rule, the deadline with the debug clock `dbg_sandbox_network_lease_clock_advance()`, revocation and expiry racing other
threads, fork(), and the refusals of untrusted code); examples/test/module-cpp-api/sandbox-network-lease/: `reset()`,
`copyFrom()` and `checkHostname()` of the C++ API; network-fixture-lease-jni.qtest (with the jni module): the check of
Java code (`QoreSandbox.checkNetworkAccess()`), which calls `checkHostname()` before it resolves a host.

examples/test/qore/classes/SandboxManager/live-rule-update.qtest: threads check while rules are added one after the
other (each check sees every rule added before the newest that an earlier check saw), while `blockPrivateNetworks()`,
`blockLocalhost()` and `setFilesystemSandboxRoot()` run (all or nothing), and a rule added after a socket, an
`HTTPClient` or a `File` was created applies to it.  These cases race real threads, so they find a torn state only
when the threads overlap; the deterministic case uses the debug hook `dbg_sandbox_held_rule_read()`
(`QoreSandboxComposition::dbgHeldRuleRead()`), which holds a read of both rule sets while a call makes more changes
than a reclamation batch: the held sets keep their contents, a new read sees the changes, and none of the sets retired
during the call is freed while the read is held (a debug build only: the hook is registered only with `DEBUG`).
