# Programs on Several Hosts: Kubernetes Client, Leadership and Fencing

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Draft of 2026-12-29, proposed for Qore 3.1; not built yet.

## 1. Summary

A supplier announces deliveries over one connection. It accepts one client at a time and sends again from any message
number. A program stores each message and the number of the last one. If its host fails, a copy on another host must
continue, and only one copy should connect; that it cannot be two is up to the supplier, not to the lease.

This needs a rule that says which copy works, and protection against a former worker that continues. Not every task
needs a leader: a check "due at 06:00" does not (`design-pending/event-rules.md`).

> **Principle:** Kubernetes, or a supervisor on each host, starts, restarts, scales and places processes. Qore has no
> process manager and no scheduler. A Qore program can talk to the cluster, say if it is healthy, stop in order, know if
> it may lead, and have its database refuse its writes after another copy has taken over.

What a user writes (all names of modules and classes except `HttpServer` and `DatasourcePool` are proposed):

```qore
%requires HttpServer
%requires SqlLeadership
%requires ServiceLifecycle

HttpServer http();
http.addListener(<HttpListenerOptionInfo>{"service": 8080});

# the lease has its own connections, so that a renewal never waits for the application's work
DatasourcePool control("pgsql:app@orders");
SqlWriteFence fence("pgsql:app@orders", "delivery_fence");
LeaderElector elector(new SqlLeaseStore(control, "delivery-feed"), fence);

ServiceLifecycle life(http, <ServiceLifecycleOptions>{"stop_timeout": 20s});
life.runAsLeader(elector, nothing sub (Leadership l) {
    # a pool that is fenced for this term of leadership only
    DatasourcePool orders = l.getPool();
    while (!l.isEnding()) {
        # one transaction: insert the message, whose number is a unique key, and store its number as the last one
        store_next_message(orders);
    }
});
life.setReady(True);
life.run();
```

If a leader fails right after a commit, the next one reads the stored number, and the unique key refuses a second
insert. Leadership alone never means "exactly once". In Kubernetes, `new KubernetesLeaseStore(k8s, "shop",
"delivery-feed")` can replace the SQL store. The fence stays the same, as it belongs to the database that is written,
not to the election.

## 2. What exists

|!Area|!Today
|HTTP client|`RestClientIo`: HTTP/1.1, 2 and 3, `ssl_ca_file`, `ssl_trust_store`, client certificates from files or data (`ssl_cert_path`, `ssl_cert_data`, `ssl_key_path`, `ssl_key_data`), tokens, one more try after a 401 answer
|Response bodies as a stream|`HttpClientConnectionManager::openStream()` in `HttpClientIo` returns an `HttpClientResponseStream`; `read()` gives each piece as it arrives, `cancel()` works from another thread. `RestClientIo` itself has this only for server-sent events and AWS event streams
|Drain|`HttpServer::stop()` drains for at most `drain_timeout` (5 s by default); `stopNoWait()` with `waitStop(timeout)` does the same with a limit for the caller; `stopImmediate()` does not drain (`design/http-server-drain.md`)
|Health answers|`HttpServer::addFastRoute()` with a `FastCell`, answered without a handler, with a time after which the value is stale (`examples/fast-routes.qr`)
|Cancellation|`cancel_thread()`, `defer_thread_cancel()`; blocked waits and database calls are woken (`design/cooperative-cancellation.md`)
|Transactions|`SqlUtil::RestartableTransaction` and `get_restart_transaction_reason()`: which errors allow the whole transaction to run again; `is_commit_outcome_unknown()`
|Row locks|`SqlUtil` select options `forupdate` and `forshare`; the second only on PostgreSQL, MySQL and MariaDB
|Mutation observer|`AbstractDatasource::setMutationObserver()`: called before each write, can refuse it, and can run statements in the same transaction (`design/datasource-mutation-observer.md`)

Nothing exists for Kubernetes, leases, leader election or write fences. A tested implementation of the TLS, in-pod and
kubeconfig rules of section 3 will be contributed. Four modules are proposed: `KubernetesClient`, `LeaderElection`
(interfaces and the elector, without dependencies), `SqlLeadership` (lease store and fence, needs `SqlUtil`) and
`ServiceLifecycle` (health and stop, needs `HttpServer`).

## 3. Kubernetes client

### Configuration

`KubernetesClient` (proposed) inherits `RestClientIo` and finds its configuration in this order. The result says which
one was used, and there is no silent change from one to the next after an error.

1. Options with a `url`: used as given, with their own TLS options.
2. In a pod: `KUBERNETES_SERVICE_HOST` and `KUBERNETES_SERVICE_PORT_HTTPS` are set and the service account token can be
   read. The token, the CA certificate and the default namespace are files below
   `/var/run/secrets/kubernetes.io/serviceaccount`
   ([documentation](https://kubernetes.io/docs/tasks/run-application/access-api-from-pod/)). The address in
   `KUBERNETES_SERVICE_HOST` is used, not `kubernetes.default.svc`, as the certificate is only guaranteed for the first.
3. A kubeconfig: the option `kubeconfig`, else `KUBECONFIG`, else `~/.kube/config`; the option `context`, else
   `current-context`. `KUBECONFIG` can [name several
   files](https://kubernetes.io/docs/concepts/configuration/organize-cluster-access-kubeconfig/); they are merged as
   documented there. `proxy-url` is used.

|!Subject|!Rule
|CA|always verified, with the cluster's CA only when one is given; a CA file that cannot be read is an error, never a reason to use the system's CAs
|`insecure-skip-tls-verify`|obeyed only when it is in the kubeconfig that was chosen, and logged as a warning; an error together with a CA; not possible in a pod
|`http:` address with a token|refused, unless `allow_plain_http` is set
|Token in a file|read again after one minute, and at once after a 401 answer; the request is then sent once more
|Client certificate|from the `*-data` keys or files; a changed certificate needs a new connection manager, so that no old connection stays in use

A pod's token [expires after one hour by
default](https://kubernetes.io/docs/reference/access-authn-authz/service-accounts-admin/), and the kubelet replaces the
file. A subclass of `RestClientIo` can override `ensureToken()` and `refreshTokenForRequest()` for this.

### Exec credential plugins

Many managed clusters need a program that prints a token or a certificate ([credential
plugins](https://kubernetes.io/docs/reference/access-authn-authz/authentication/#client-go-credential-plugins)). A
kubeconfig is then a file that starts programs, and the Kubernetes documentation warns of untrusted ones. Therefore:

- Without an opt-in, such a user entry raises `KUBERNETES-EXEC-REFUSED`. The opt-in is `exec_plugins`, a list of
  absolute paths that the caller gives; it is never read from the kubeconfig or the environment. A relative command is
  made absolute from the kubeconfig's directory, a bare name is looked up in `PATH`, and the result is compared.
- The code that starts it is marked with the functional domain `QDOM_EXTERNAL_PROCESS`, the domain for starting other
  programs (`QDOM_PROCESS` is for control of the own process).
- The `process` module, loaded with `%try-module`, runs the command without a shell and checks the `SandboxManager`'s
  right to execute the file. `system()` and backquotes use `/bin/sh` and are not suitable.
- The list only limits which file runs. Its arguments and environment come from the kubeconfig, which must be trusted.
- There is no standard input (`interactiveMode: Always` is an error), a limit for time and output, and the output is
  never logged. The credential is kept until its `expirationTimestamp` or a 401 answer, as documented.

### Resources: untyped

Recommended: requests and results are `hash<auto>`, as the API sends them. Typed are only the parts that every resource
has or that the module makes itself: the reference to a resource, list options, watch events and errors.

```qore
KubernetesClient k8s();

hash<KubernetesResourceRef> pods = <KubernetesResourceRef>{"version": "v1", "resource": "pods", "namespace": "shop"};
foreach hash<auto> pod in (k8s.list(pods, <KubernetesListOptions>{"label_selector": "app=delivery"})) {
    printf("%s: %s\n", pod.metadata.name, pod.status.phase);
}
```

Types for all resources would be thousands of generated lines for each Kubernetes version, without custom resources.

- `resource` is the plural name in the URL. Without `namespace`, that of the configuration is used, unless
  `all_namespaces: True` or, for resources such as nodes, `cluster_scoped: True` is given.
- Operations: `getObject()`, `list()`, `create()`, `replace()`, `patch()` (merge, JSON and server-side apply),
  `remove()`. `replace()` sends the object's `resourceVersion`, so somebody else's change gives a conflict. Redirects to
  another origin are refused.
- An error answer is raised as `KUBERNETES-API-ERROR` with a typed argument: HTTP code, `reason`, message and
  `Retry-After`. Reads are tried again after 429 and 5xx answers with a growing, random delay; creations are not, as the
  first one can have succeeded. A data provider comes later, if somebody needs it.

## 4. List and watch

`openStream()` reads a body in pieces already. Two things are missing, which a method `RestClientIo::restStream()`
(proposed, step b1) adds:

- the token, its renewal, and the masking of secrets in errors, which `getConnectionManager().openStream()` leaves out;
- **a limit for data that nobody has read yet.** Today the streams of all three protocols put received data into a
  `Channel(-1)`, which has no limit. The limit must be where data comes in: stop reading the socket (HTTP/1.1) or give
  no more flow control credit for this stream (HTTP/2 and 3), or else end the stream with an error. It must not block
  the shared I/O thread or other streams, and must not drop data silently. Decompressed bytes count as well.

```qore
KubernetesWatch w = k8s.watch(pods, <KubernetesListOptions>{"label_selector": "app=delivery"});
on_exit w.close();
while (*hash<KubernetesEventInfo> ev = w.next()) {
    printf("%y %s\n", ev.type, ev.object.metadata.name);
}
```

`KubernetesWatch` runs the cycle that the [API
documentation](https://kubernetes.io/docs/reference/using-api/api-concepts/#efficient-detection-of-changes) describes:

1. **List** with `limit` (500) and `continue` until the end. All pages show the same moment. Each page is given to the
   caller when it arrives. If a `continue` token has expired (410), the list starts again from its first page.
2. A `Synced` event tells the caller that the list is complete.
3. **Watch** from the list's `resourceVersion`. Lines are divided before decoding, as a piece can end in a character.
4. A `BOOKMARK` only moves the stored `resourceVersion` forward. The server need not send any, so nothing waits for one.
5. When the connection ends, the watch continues from the last version that the caller got, after a growing delay if the
   connections end quickly. Each watch asks for a random `timeoutSeconds` of 5 to 10 minutes; if the server has not
   ended it 30 s after that, the client does, as a dead connection does not report itself.
6. When the version has expired (HTTP 410, or an `ERROR` event with code 410 in the stream), or the stream ended at its
   limit, the cycle starts at 1. By default, etcd keeps changes for 5 minutes.

|!Question|!Answer
|What does the caller get after a new list?|the difference to what it **was given**, also on pages of a list that was not completed: `Added`, `Modified` for another `resourceVersion`, `Deleted` for what is gone
|What is in `Deleted` then?|only UID, namespace, name and the last known version; the watch does not keep objects. For a new object with an old name, `Deleted` comes before `Added`
|Duplicates|an object with the same UID and version is given once. Intermediate states can be missing after a new list, so code must act on the state, not count events
|Are versions compared by size?|no, only for equality. Order is guaranteed for all types only from Kubernetes 1.35
|Interrupted during a list|it starts again; `Deleted` is only sent when a list is complete
|Cancellation|`close()` from any thread, also during a list or a delay; `next()` then returns `NOTHING`. `cancel_thread()` ends it with `THREAD-CANCELLED`
|Memory|limits for known objects (100000), the size of a page and a line, and unread bytes; an exceeded limit is an error or a new list, never a silent loss

## 5. Health

`ServiceLifecycle` adds two paths to an `HttpServer`, built on fast routes with one `FastCell` each:

|!Path|!Says|!Kubernetes then
|`/livez`|the process works. It does **not** check databases or other services|restarts the container after repeated failures
|`/readyz`|new requests can come, also without leadership|takes the pod out of the endpoints of its services

A liveness check that fails because a database is slow restarts all copies at once; the [probe
documentation](https://kubernetes.io/docs/concepts/workloads/pods/probes/) warns of this.

- `/livez` follows the application's heartbeat (`life.alive()`), if it gives one. `/readyz` starts as "not ready";
  `life.setReady(True)` is the application's decision.
- When a cell is stale, a fast route passes the request to the normal handlers. The module adds handlers that answer
  503; otherwise a default handler could answer 200.

## 6. Orderly stop

On deletion of a pod, Kubernetes runs the `preStop` hook, sends SIGTERM, and sends SIGKILL when the grace period (30 s
by default, with the hook included) ends. **At the same time** the pod is taken out of the endpoints
([documentation](https://kubernetes.io/docs/concepts/workloads/pods/pod-termination/)). So new requests can still come
after SIGTERM, and the program gets no message when the last one has passed.

The order of `ServiceLifecycle::run()`:

1. The signal handler only puts the signal into a queue; the stop runs in a normal thread. A second signal is ignored.
2. Readiness becomes "not ready". No new background work starts: `Leadership::isEnding()` is `True`.
3. Optional `unready_time` (0 by default): the server still accepts requests. In Kubernetes, the `preStop` hook `sleep`
   is the better place; the option is for other load balancers.
4. `HttpServer::stopNoWait()`, then `waitStop()` with the time that is left, or not at all if none is left, as
   `waitStop(0)` waits forever. `stop()` is not used, as it also waits for a handler that never ends.
5. The background work gets the time that is left. Then its threads are cancelled with `cancel_thread()`; they still can
   clean up with `defer_thread_cancel()`.
6. The leadership is released, **only if the work has ended**. Otherwise the lease is left to expire.
7. If all threads have ended, pools are closed and the process ends normally. If not, the program logs which ones are
   left. Nothing is promised then: the hard limit is the SIGKILL of Kubernetes or of the supervisor.

Requests in step 4 can need the leader's writes, so the leadership ends after the server. `stop_timeout` must be shorter
than the grace period less the hook.

## 7. Leadership

```qore
class AbstractLeaseStore {
    abstract *hash<LeaseRecordInfo> read();
    #! writes the record only if the stored one is still "seen" (or none exists); False if somebody was faster
    abstract bool write(hash<LeaseRecordInfo> new_record, *hash<LeaseRecordInfo> seen);
}
```

The record has the holder, the duration, a `term`, a `version` that changes with every write, a `write_id`, which is a
new UUID for each attempt to write (in a `Lease` an annotation), and the `issuer`, the identity of the record itself.
All rules are in `LeaderElector`:

|!Store|!Conditional write, also for a release|!Creation|!`issuer`
|`KubernetesLeaseStore`|a `coordination.k8s.io/v1` `Lease`, replaced with its UID and `resourceVersion`|`create()`; a conflict means that somebody was faster|the UID of the `Lease`
|`SqlLeaseStore`|`update ... where name = ... and issuer = <seen> and version = <seen>` in its own transaction|insert; the same for a duplicate key|a UUID made with the row

- **Term.** It starts at 1, and every acquisition raises it by one, also by the same host. In a `Lease` this is
  `leaseTransitions`; at its largest value, nobody can acquire it any more (error). The holder's name includes a UUID
  made at the start of the process. A release removes the holder and keeps the term. The `Lease` is only for this
  purpose: another writer that changes the term breaks the protocol.
- **Unknown answer to a write.** Read again. Only the `write_id` of this attempt, with the same `issuer`, proves that it
  was stored, also for a release. The own holder and term prove nothing: they are there after a lost renewal too. If a
  later read shows an earlier attempt of our own, that one counts. Time always counts from the **start** of the attempt
  that is proven, and without proof `renew_deadline` does not move.
- **Clocks.** No time from another host or the database is compared with the local time. A candidate can take over when
  it has seen no change for the duration **in the record**, on its own `clock_get_monotonic_us()`. This is the method of
  the [Go client](https://pkg.go.dev/k8s.io/client-go/tools/leaderelection); it accepts wrong clocks, but not clocks
  that run at very different speeds. A candidate that has just started always waits one full duration.

|!Value|!Default|!Meaning
|`lease_duration`|15 s|a candidate waits this long without a change
|`renew_deadline`|10 s|the leader gives up if no renewal succeeded for this long, counted from the **sending** of the last successful one
|`retry_period`|2 s|between two tries, with a random part
|`request_timeout`|3 s|limit for each read or write of the record

The first three are the Go client's. `lease_duration > renew_deadline > request_timeout + retry_period` is checked.

**Course.** An acquisition has a fixed identity: `issuer`, `term` and, later, `epoch`. Renewals start at once, in their
own thread and on their own connection. Then the fence is advanced (section 8), which can take long. Before the work
starts, the elector checks again that this acquisition is still valid. A loss cancels a waiting advance with
`cancel_thread()`; if it commits at that moment, no work starts.

**Loss is final for an acquisition.** An answer that comes after `renew_deadline`, from a renewal or from the fence,
changes nothing, also if it says "success". On loss, `isEnding()` becomes true, the pool of this acquisition refuses
writes locally, and the thread of the work is cancelled after a short time. The elector becomes a candidate again **only
after the work has ended**. Threads that the work left behind keep the old pool and can never use a later epoch. An
exception from the work releases the lease.

**Not promised:** that only one process believes to lead. A paused leader cannot see that its time has passed, and its
next instruction can be a write. On Linux, the monotonic clock also stands still while a machine is suspended.

## 8. Fencing

The database refuses the writes of a former leader **after its successor has advanced the epoch**. The end of a lease
alone changes nothing there; until then, only the local check of section 7 stops a former leader.

### Epoch

A table with one row (`delivery_fence` in section 1), in the database that is written, holds `epoch`, `issuer`, `term`
and `holder`. The application creates the table and the row (epoch 0, no issuer) from a description that the module
gives; a missing row is an error, and no writer makes it.

A new leader **advances** it on a connection and in a transaction of its own:

1. `lock table <fence> in exclusive mode`, which waits for the open transactions that hold the fence.
2. The same `issuer`, `term` and `holder` are stored already: the answer to an earlier commit was lost; use that epoch.
3. Another `issuer` is stored: refused with `FENCE-ISSUER`. The first advance binds the fence to its issuer.
4. A `term` that is not higher: refused with `FENCE-CLAIM-OLD`.
5. Else `epoch + 1` with the new data, then commit.

If a `Lease` or lease row is deleted and made again, it has another issuer, and nobody can lead until an administrator
calls `fence.rebind(<new issuer>)`. This raises the epoch under the same lock, sets the term to 0 and retires the old
issuer. It cannot be automatic: an old candidate of the deleted `Lease` that wakes up looks just like a new one.

### The check

For each acquisition, the fence opens a pool of its own with a mutation observer that has this one epoch. At
`SQL_MUTATION_EVENT_PRE_EXEC`, the observer runs on the pool, and so on the connection of the write, which its thread
holds:

1. `select epoch from <fence> for share`, with `exec()`: one statement locks the row and returns the epoch. It starts
   the transaction of the write, or joins it.
2. If the epoch is ours, the write runs. Later writes of the transaction (`tx_id`) need no new check. After a refusal or
   an error of the check, the transaction must be rolled back.

> A protected transaction of the former leader either commits before the new epoch exists, or its writes are refused.

- Writers do not wait for each other. A takeover waits for them, or they wait for it and then see its epoch.
- `select ... for share` takes the table lock `ROW SHARE`, which [conflicts with
  `EXCLUSIVE`](https://www.postgresql.org/docs/current/explicit-locking.html). The takeover uses the table lock to get a
  place in the queue; with row locks only, steady writers could keep it waiting. This is to be tested.
- The module sends the SQL itself: `SqlUtil` starts a transaction for `forshare`, which an observer may not do.
- A rollback to a savepoint releases locks that were taken after it. A `savepoint` sent with `exec()` or `execRaw()`, as
  `SqlUtil` does, goes through the observer first, so the fence is held before it exists. To be confirmed in step e1.
- The pool holds the observer, and the observer needs the pool: it holds the pool weakly, or no pool would be released.

**What is protected (first version):** PostgreSQL, and writes through the pool of the acquisition itself.

|!Not protected|!Why, and what happens
|`copy()`, `newDatasource()`, `newPool()` of the pool|they inherit the observer, but it cannot reach **their** connection: its lock would be held by another one. The pool's class overrides these methods with an error, `FENCE-DERIVED`. `SqlUtil` functions that open a second connection fail with it. C++ code can still go around this; step e3 closes it in the core
|SQL that writes, given to a select method|for Qore this is a read, without an event. Use `exec()`, which also returns rows; `SqlUtil` does so for `returning`
|SQL text that ends the transaction (`exec("commit")`), or several commands in one text around a commit|the lock ends unseen. Not allowed on this pool; it cannot be detected
|a native bulk load as the first write|`pgsql` reports its start only when the server is already in COPY mode, where no other statement can run. Refused with `FENCE-BULK-LOAD`, unless a write of the same transaction was checked before. The option `bulk_load` of `BulkSqlUtil` is off by default

### Two different errors

|!Error|!Cause|!What to do
|serialization failure of the database (SQLSTATE `40001`)|with *repeatable read* or *serializable*, the row changed after the transaction's snapshot|roll back and run the **whole** transaction again; the fence passes the error on unchanged, so `RestartableTransaction` recognizes it
|`FENCE-LOST`|the epoch is another one|final. The pool refuses every later write without asking the database, and this leadership ends

The retry is not a second chance: after a takeover, the new transaction sees the new epoch and gets `FENCE-LOST`, which
never allows a restart. After a local loss, the pool refuses with `LEADERSHIP-ENDED` and does not ask the database. But
`40001` alone does not prove a loss, and must not end a valid leader. A select without the row lock would be wrong: in
*repeatable read* it can return the old epoch.

**Autocommit** would end the lock before the write: it is off in this pool, and `FENCE-AUTOCOMMIT` if switched on.

**Open transactions:** the takeover must not pass an open write. If the other host is gone, the database can keep its
session for hours. The fence reports this after 30 s and waits on. The documentation names the server's settings.

**Other databases:** they raise `FENCE-NOT-SUPPORTED`. MySQL and MariaDB have shared row locks, but DDL ends their
transactions. Oracle has no shared row lock. Each needs its own design and tests.

### What fencing cannot promise

Not covered are:

- e-mails, HTTP calls, messages and files. The receiver must check a growing number (`Leadership::getEpoch()`), or the
  call needs an idempotency key. The usual way is an *outbox*: write it into a fenced table, send from there, and accept
  that it can come twice.
- a second database, which needs its own fence; reads; and other connections, as the observer is not an access right.

## 9. Without Kubernetes

|!Need|!What to use
|start and restart|a supervisor on each host, such as systemd; its stop time takes the place of the grace period
|one worker among several hosts|`SqlLeaseStore` and `SqlWriteFence`; the common database must be highly available itself
|new requests only to healthy copies|a load balancer that asks `/readyz`
|messages between hosts|modules that exist: `zmq` (direct, with CURVE encryption), `nats` (JetStream keeps messages), `amqp` (a broker with transactions)
|work for all copies|a queue table with `forupdate` and `lock_wait: "skip_locked"`; no leader is needed

## 10. Failure cases

|!Case|!Result
|leader cannot reach the API server but the database|it gives up at `renew_deadline`. If it is stuck, the database refuses its writes only after the next leader has advanced the epoch
|leader is paused, resumes after the takeover|its first write gets `FENCE-LOST`, or `40001` and then `FENCE-LOST`
|leader is paused inside a transaction that has written|the takeover waits until it commits, rolls back or the server ends the session
|candidate is paused before it advances the fence|its successor has advanced: `FENCE-CLAIM-OLD`. Else its late success is ignored, as its acquisition is lost
|`Lease` is made again, a candidate of the old one resumes|`FENCE-ISSUER`, also if this is repeated
|the database fails over to a copy that lost commits|term and epoch can go back. Synchronous replication is needed; the documentation says so

## 11. Security and sandboxing

- `KubernetesClient` is marked with `QDOM_NETWORK`, and reading of configuration with `QDOM_FILESYSTEM` and
  `QDOM_EXTERNAL_INFO`. The host's token and certificate are given only to code that may have them
  (`SandboxManager::callerMayReceiveHostSecrets()`); other code must give its own options.
- Tokens, keys and the output of plugins are masked in logs and exceptions. The body of a `Secret` is never logged.
- The election needs `get`, `create` and `update` on `leases` in one namespace. Who may change the `Lease` can take the
  leadership.
- `set_signal_handler()` needs `QDOM_PROCESS` and is refused to restricted code, so `ServiceLifecycle::run()` belongs to
  the main program. Without signals (`qore -b`), `life.stop()` starts the same course.

## 12. Tests and steps

**The test that can disprove the approach** (PostgreSQL, in *read committed*, *repeatable read* and *serializable*):
leader A is a process of its own and is stopped with `SIGSTOP` before its first write, between the snapshot and the
first write, between two writes, and before the commit. B starts a takeover. The test sees in `pg_locks` if B waits, and
from B if its advance is committed; then A continues with `SIGCONT`. No protected write of A's epoch may commit after
B's committed advance, and B may wait only while A holds the fence. The same runs with many short writers and one long
one.

- Fence: the same backend PID for check and write (statements, prepared statements, native COPY and its fallback); each
  derived handle is refused, also with an open transaction in the child and an idle parent; savepoints; autocommit.
- Elector, with a store and a clock made for tests: loss while the advance waits, a late "success" of a renewal and of
  the advance, a new term in the same process while old threads still write, a `Lease` made again (X, Y, X) with late
  renewals and releases of X, a lost answer to each write; reads that
  work while every renewal is lost before its commit (the leadership must end at `renew_deadline`); a release that
  arrives after a takeover.
- Example: the leader dies after the commit, or its outcome is unknown; each message is stored once.
- Watch: a caller that stops reading while another stream continues; `close()`; 410 in the answer, in the stream and for
  `continue`, cuts at any byte and during a list. After random changes, the state must equal that of the server.
- Client: a replaced token file, a wrong or missing CA, an exec entry without opt-in, in a sandbox, or hanging.
- Stop: a handler that never ends, and work that ignores its end (no release). One series on a small real cluster.

Steps; each starts when the one it needs is accepted:

|!Step|!Contents|!Needs
|a|`KubernetesClient`: configuration, TLS, tokens, client certificates, requests, errors|-
|a2|exec plugins|a
|b1|`RestClientIo::restStream()` with the limit for unread data in `HttpClientIo`|-
|b2|list and watch|a, b1
|c|`ServiceLifecycle`: health and stop|-
|d1|`LeaderElection` and `SqlLeaseStore`|-
|d2|`KubernetesLeaseStore`|a, d1
|e1|prototype of the fence with the test above|-
|e2|`SqlWriteFence`|d1, e1
|e3|in the core: an event names the object and connection that issue the write, and the observer can run on this connection. Then derived handles can be refused without gaps, and later allowed|e1
|f|leadership in `ServiceLifecycle`, the example of section 1, with and without Kubernetes|c, d2, e2

## 13. Out of scope

- A process manager, scheduler, automatic scaling, or an operator framework; a consensus protocol in Qore.
- Deadlines such as "due at 06:00 on working days": `design-pending/event-rules.md`; they need no leader.
- Moving open sessions to a new process, and handing over open listeners: named, not designed.
- Kubernetes' coordinated leader election (beta), `exec`, `attach` and `port-forward`.

## 14. Alternatives

|!Alternative|!Why not
|types generated from the OpenAPI schema|section 3; possible later on top of the untyped client
|only a lease, checked before each write|the pause can come between check and write
|only a database lock that the leader keeps (`pg_advisory_lock`)|it ends with the connection, often unseen; the writes use other connections
|`where epoch = <mine>` in each statement|each statement must have it, and one that is forgotten is not seen; inserts need another form

## 15. Questions

Decided: PostgreSQL is the first database for the fence (section 8).

|!Question|!Recommendation
|Is leadership without Kubernetes part of the promise?|yes: database leadership, fence, health and stop, and nothing more
|One module or four?|four; `ServiceLifecycle` could become part of `HttpServer` if it stays small
|Must an administrator bind the fence to a new `Lease` by hand?|yes; a stop that somebody must end is better than two leaders that put each other out
