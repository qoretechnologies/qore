# OpenTelemetry Tracing, Metrics and Log Correlation for Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Accepted for Qore 3.1 on 2026-12-25; not implemented. Section 13 lists the decisions.

**Reviews:** drafts 1 to 3 each had two independent reviews. For draft 3, one agreed and one agreed with a required
change, which is made here (section 15).

## 1. Summary

An operator of a Qore program should be able to see each request as a trace: the HTTP request that came in, the SQL
statements and outgoing HTTP calls that it made, how long each took and which failed, connected with the traces of
services in other languages. The program should also give metrics, and its log lines should name the trace that they
belong to.

The design has two parts, as OpenTelemetry itself has:

- **A small API in libqore** (`Qore::Telemetry`): the current trace context of a thread, spans and metric instruments.
  The library's own HTTP, SQL and other code calls it. Without a provider it does nothing.
- **A module, `OpenTelemetry`** (the SDK): sampling, batching, OTLP export and configuration. Only an application loads
  it, and one call turns it on:

```qore
%requires OpenTelemetry

OpenTelemetry::init(<OtelOptions>{"service_name": "orders"});
```

After that call, requests served by `HttpServer`, requests sent by the HTTP clients and SQL statements are traced with
no change in the program.

## 2. What exists

Checked in `develop` at `5f075242da`:

| Area | Today | Enough for tracing? |
|---|---|---|
| Trace context, spans, OTLP, Prometheus output | nothing | no |
| `HTTPClient::setEventQueue()` | events per request, over HTTP/1.1, 2 and 3 | no: it is set on each client, and events are read later from a queue, so it cannot add a header to the request |
| `AbstractDatasource::setMutationObserver()` | events before and after each statement, also reads on request | no: it is an admission check with one observer per datasource, and its events have no SQL text by design |
| `HttpServer` | `after_send` tells a handler when its response was sent; a separate inline path skips the context setup and logging | the points exist, the calls do not |
| `CallContext`, `ThreadTask` | carry the sandbox and the restrictions of a caller to another thread | the right places to carry a trace context too |
| `AbstractAsyncAction` | carries the event sink of a request, no caller context | must be extended |
| `LlmTelemetry`, `LlmTelemetryObserver` | summaries without prompts, normalized token counts | yes, as the source of LLM spans |
| `DatasourcePool::getUsageInfo()`, `AbstractConnectionPool::getStats()`, `AsyncIoController::getInfo()` | statistics on request | yes, as sources of metrics |
| `protobuf` module | encodes messages from a schema | yes, for OTLP |

`HttpClientConnectionManagerBase::request()` can repeat a request by itself when a pooled connection turns out to be
closed. Code outside the library cannot see this, so only the library can report every attempt.

`HttpServer` answers a request in one of three ways: a handler on the handler pool, an inline handler on a callback
worker, or a fast route on the I/O thread, which costs a few microseconds and runs no Qore code.

## 3. Why the API is in libqore

A module written only in Qore could not do the job, for three reasons:

1. **Context must follow the work.** A request moves between I/O threads, callback workers and handler threads. Only the
   library sees every hand-off.
2. **I/O threads never run Qore code** (`design/async-socket-io.md`), but some events happen there.
3. **Library modules must not depend on the SDK.** `HttpServer` and `SqlUtil` cannot require a module that most programs
   do not use.

Speed is *not* the main reason. I measured recording in Qore code on a busy host (best of 7 runs, load above 90, so
the values are rough):

|!Operation|!Time
|`get_thread_data()`|0.8 - 1.3 us
|a span with 8 attributes, recorded in Qore|6 us
|the same, and pushed on a `Queue`|10 us
|`make_json()` per span, in a batch of 512|4.5 us

So recording is native: the check whether tracing is on, the span and the queue are in libqore. Only the conversion of
batches and their export are Qore code in the module.

**Alternative: the C++ OpenTelemetry SDK.** Not chosen. It adds a large dependency to libqore, its thread-local
context does not follow Qore's hand-offs, and its protobuf and Abseil versions can conflict with those of the
`protobuf` and `grpc` modules in one process.

## 4. Trace context

A `TraceContext` is an immutable, reference-counted C++ object: trace ID, span ID, flags, `tracestate`, whether it
came from another process, and a flag that suppresses instrumentation. Each thread has at most one current context, a
pointer in its thread data.

It is **not** stored with `save_thread_data()`: that data belongs to a Program and is in the `THREAD_CONTROL` domain,
and a trace crosses Programs.

|!Hand-off|!Rule
|`background`, `q_start_thread()`|the new thread starts with the context of the code that starts it
|`ThreadPool::submit()`, `call_async()`, `parallel_map`|the task runs with the context of its submitter
|`get_call_context()`, `with_call_context()`|the trace context is captured and installed with the rest
|an operation of the asynchronous I/O controller|captured at `submit()`; each item given to the callback dispatcher carries it: completion, `abort()`, continuation, stream notification and native task
|`Future::get()`|the waiting thread keeps its own context; a callback of the future runs with the context of the operation
|cancellation|the cancelled work keeps its context; that of the canceller is never used
|timers|**none**. The controller has only one-time timers, and a repeating one arms the next from its callback, so an inherited context would make one trace that never ends. Code that wants the context captures it
|`Queue`, `Channel`|not carried: `Span::getContext()` gives a value that a program can send and use as a link
|a server request|belongs to the exchange, never to the socket or the thread: read from each HTTP/1.1 request and each HTTP/2 or HTTP/3 stream
|persistent sessions, worker threads of a library module|start with none, and install the context of each request or item

**Every reusable thread installs a context for each item, also an empty one**, and restores the previous state after
it. A worker that only sets a context when there is one would keep that of the item before.

Installing a context and restoring the previous one uses a scope object, so an exception cannot leave a wrong context.
The trace context grants nothing: `with_call_context()` keeps its checks, and a trace context is never one of its
reasons to accept or refuse.

## 5. API for programs

```qore
# the usual form: the span ends when the code returns, and records an exception that leaves it
hash<auto> r = with_span("import file", {"file.name": name}, hash<auto> sub () {
    return import_file(path);
});

# a scope: the span ends at the end of the block
{
    SpanScope span("parse");
    span.setAttribute("records", n);
}

# work that ends elsewhere: not made current
Span s = start_span("wait for answer");
s.addEvent("sent");
s.end();

our MetricCounter orders = Meter::counter("orders.accepted", "{order}", "orders accepted");
orders.add(1, {"channel": "web"});
```

- `SpanScope` cannot see an exception in its destructor, so `with_span()` is the documented default. `SpanScope` has
  `recordException()` for use in a `catch` block.
- A span that is destroyed without `end()` is ended then and marked with `qore.span.abandoned`.
- `get_trace_context()` returns the current `traceparent` and `tracestate`, for protocols that the library does not cover.
- Attributes are strings, integers, floats, booleans and lists of one of these. Other values raise an exception if a
  provider is active **and** debugging is enabled; otherwise they are dropped and counted, as telemetry must not break a
  program.
- Limits: 128 attributes, 128 events and 128 links per span, 4096 bytes per string.

## 6. What the library reports by itself

Names and attributes follow the semantic conventions of OpenTelemetry. The HTTP and database span conventions are
stable except for single attributes.

|!Source|!Span|!Where
|`HttpServer`|server span, named `GET {route}`|a completion token made when the header is parsed and completed exactly once: sent, failed, replaced by a filter or an error, reset, timed out or disconnected. If a filter replaces the response, the token moves to the new one. `after_send` alone is not enough: it reports `False` for some responses whose sending cannot be observed
|`HttpServer` fast routes|no span; counted in the metrics|a span would cost as much as the request
|HTTP clients|one client span per attempt, with `http.request.resend_count`|the `submitRequest()` function of the poll operation of each protocol (HTTP/1, 2 and 3), where all paths meet, also programs that use a poll operation directly. An attempt token is made before a connection is acquired, as that can fail with no request sent, and goes with the request to the end of the body
|SQL|client span per execution|the calls of the DBI driver in `Datasource` and `QoreSQLStatement`, not in `DatasourcePool`, which calls `Datasource` and would count twice. It includes bulk loads and the implicit execution of a statement by `next()` or `fetch*()`; fetching rows is not part of the span. Waiting for a pool connection is an attribute and a metric
|`QoreLlmUtils`|LLM call span with model and token counts|`LlmTelemetryObserver`; its HTTP attempts are children
|`RestHandler`|none of its own; it sets the route|

**Attempts.** Each redirect and each authentication retry is an attempt with its own span and `traceparent`; there is
no enclosing HTTP span, as the convention asks. A request that a closed connection refused before anything was sent is
not a resend: it is an event on the span of the next attempt, or the error of the request if there is none.

**Routes.** A span name must have few different values, so a path with an ID in it cannot be used. `RestHandler` and
the OpenAPI and Swagger handlers know their route. Another handler can set it with `cx.http_route`; without it the
name is only the method. The value from a restricted handler is not used.

**Long responses.** Server-Sent Events and WebSocket connections can last for days. Their server span ends when the
stream is established, the context is removed then, and messages are not traced in the first release.

**Errors.** 5xx marks a server span as failed, 4xx and 5xx a client span. A Qore exception gives `error.type` its
error code. The description is not recorded by default, as it can hold data.

**The exporter's own requests** run with a private suppress flag, which also covers their repeats, metrics, log export
and headers, so that they do not make telemetry that must be exported again. Programs cannot set it.

## 7. Private data

Telemetry often goes to another company, so the default records what is safe and an option adds more.

|!Data|!Default|!Option
|query string of a URL, in client and server spans|the names of the parameters; every value is `REDACTED`|a list of parameters whose values are kept; `url_query: False`
|user and password in a URL|removed|none
|URL path|recorded, as the convention requires; a library client whose service puts a token in the path marks it, and the token is replaced|a function that rewrites the URL, for client and server spans
|HTTP headers and bodies|not recorded|a list of headers; never `Authorization` or cookies
|SQL text with binds|recorded as the program gave it, before `%s` and `%d` are replaced, up to 4096 bytes|`sql_text: False`
|SQL text of `execRaw()` and `prepareRaw()`|**not recorded** (decision 6)|`sql_raw_text`
|SQL bind values|never recorded|none
|LLM prompts and answers|not recorded|none in the first release
|exception descriptions, call stacks|not recorded|`exception_details`

**SQL text** is recorded by default, as the convention does for parameterized SQL (decided 2026-12-25). Private data
belongs in values bound with `%v`, which are never recorded. `%s` and `%d` put their values into the text, so the text
is taken before they are replaced: the span shows `select * from %s where id = %v`. A value that a program
concatenates into the statement itself is recorded, as the library does not inspect SQL text. The documentation must
say this.

**`SqlUtil` does not bind every value today.** I printed its statements:

|!Call|!Text
|insert, update, delete, simple conditions, `op_like()`|only `%v`
|`op_in("A", "B")`|`name in ('A','B')`
|`cop_value("A")` in `cop_coalesce()`|`coalesce(name,'A')`
|`uop_append("A")`|`name = name \|\| 'A'`
|a table made from a query, on Oracle|every bound value is replaced by a literal, as Oracle does not accept binds there (from the code, not printed)

A program that does everything right would so export private values. These literals are made by `getSqlValue()`, and
some cannot be bound, because the text of a column expression is copied to other places in the statement. **Before SQL
text is exported, `SqlUtil` must make a second text for telemetry, in which each literal made for a value is `?`.** It
is made together with the statement, not from it afterwards, as a finished text no longer shows which literals were
values. Binding the values of `op_in()` is a separate question, as databases limit the number of binds. The drivers
and other library modules need the same audit.

The methods of `Datasource` take a variable number of bind arguments, so the text cannot be one more argument.
`SqlUtil` gives it in a scope around the call, together with the SQL text that it belongs to. The driver call uses it
only if it executes exactly that SQL, and a statement copies it when it is prepared, as it can be executed later or by
another thread. If the SQL differs, for example because a callback of the program changed it, only the summary is
recorded.

**Raw SQL** has no binds, so the reason for recording text does not apply to it. It is mostly DDL, and DDL can hold a
password (`create user ... identified by ...`).

`SqlUtil` knows the operation and the table without parsing. It gives them to the driver call as `db.query.summary`
(for example `SELECT orders`), so its spans have good names without parsing. A span of other SQL is named after the
database system.

## 8. Trust between services and inside a process

**Incoming headers.** `traceparent` comes from the client and can be forged. W3C warns that a caller can set the
sampled flag on every request to cause load. For each listener:

- `continue` (the default): the trace is continued. The caller's sampled flag is honored up to a limit per second; above
  it, the trace is continued as *not sampled*. (Asking the local sampler instead would give no limit, as its default
  records everything);
- `link`: a new trace starts, with a link to the caller's; for servers on the public Internet;
- `ignore`: the header is not read.

An invalid header is ignored and never fails a request. The documentation recommends `link` for public servers.
Independently of the headers, `max_spans_per_second` limits what the process records.

**Outgoing headers.** `traceparent` holds random IDs and is sent to every host by default; a list of hosts can limit
it. A header that the program sets itself is kept for its host and not sent on after a redirect to another origin. The
list is checked again for every redirect. `baggage` is not implemented in the first release, as it carries program
data to every called service.

**Restricted code** (a `Program` with restrictions or a sandbox). Telemetry leaves the process, so a span name, an
attribute, a metric label or an error code is a way to send data out for code that has no network access. Marking or
prefixing it does not prevent that. Therefore:

- **by default, restricted code records nothing through the API.** Its calls do nothing, and `get_trace_context()` returns
  nothing. The automatic spans for the work that the library does for it are made, with values that the library
  chooses from a fixed list of attributes: no SQL text, URL path or parameter names, route, method that is not a standard
  one, or error code given by that code. A host name is recorded only if the host allowed that destination. They count
  against a limit per sandbox too;
- the host can allow it for a sandbox. Then there are limits per sandbox for spans in progress, queued bytes, instruments
  and label combinations, and its spans have `qore.restricted=true`;
- the restrictions and the sandbox of the caller are captured with each HTTP request, SQL statement and asynchronous
  operation, as its end can be handled by a trusted thread. The stricter of the captured and the current ones applies;
- the caller is checked at every call that reads or changes a span, also on an object that trusted code passed to it, not
  only when the span is made;
- it can never set the provider, its options or a function that rewrites URLs, nor flush or shut
  down; the rule for process-wide registries applies (`design/module-sandboxing-audit-guide.md`);
- `tracestate` is never given to it, and errors of the exporter, which can name internal hosts, go to the host's log only.

## 9. The `OpenTelemetry` module

**Recording.** A finished span goes into a bounded native queue: 2048 spans and 16 MiB, whichever is reached first,
with at most 64 KiB per span, checked before anything is copied. (The number of spans alone is no limit: 2048 spans
with the largest attributes of section 5 are 1 GiB.) When it is full, new spans are dropped and counted; the program
never waits for telemetry. Spans in progress have a limit of 16 MiB as well, and there can be 1000 metric instruments.
A worker thread takes batches (512 spans, or every 5 s) and exports them. No lock of the queue is held while a batch
is converted, exported or logged.

**Protocol.** OTLP over HTTP with protobuf, with gzip, through its own connection manager. The `protobuf` module is
bundled with Qore, and this is what most back ends accept. JSON is an option, useful for debugging and where the
`protobuf` module is not built. OTLP over gRPC is left out: collectors accept HTTP. Redirects of the collector are not
followed, as the requests carry its credentials.

**Failures.** Repeated only for 408, 429, 502, 503 and 504, with `Retry-After` or increasing delays, and never after a
partial success. The first failure is logged, and then one summary per minute. The counts are also metrics.

**Sampling.** `parentbased_always_on`, the default of the specification; `parentbased_traceidratio` and the other
standard samplers can be set. The decision is made at the start of the trace.

**Configuration.** The standard `OTEL_*` environment variables for the endpoint, headers, protocol, service name,
resource attributes, sampler and batch sizes, plus `OTEL_SDK_DISABLED`. Values given in the program win. Loading the
module does nothing until `init()` is called, so that a module that requires it cannot turn telemetry on.

**End of the process.** The module cannot do this when it is unloaded: the library waits for all threads before it
unloads modules, so the worker would keep the process from ending. `init()` registers an exit hook with
`register_exit_hook()`, which runs before that wait:

1. stop accepting spans, and wait for those being added;
2. tell the worker to export what is queued. Only the worker exports, so the hook and the worker cannot do it twice;
3. cancel the request that is still running before the time limit ends, so that there is time left for the worker to stop,
   and wait for the worker, with no lock held.

**One** time limit (default 5 s) covers all of this: spans being added, batches, repeats, connections, the cancellation
and the end of the worker. This can only be promised because the worker runs no code of the program and each of its
operations can be cancelled; the metrics have no callbacks for this reason (section 10). The hook catches its
exceptions, as an exception would change the exit status of the program, and `init()` creates everything that the export
needs, so that a program that ends before its first export does not have to create it then.

`OpenTelemetry::shutdown(timeout)` does the same earlier and can be called more than once. It is refused on the worker
and on callback threads, where it would wait for itself. When a process ends with `exit()` while other threads run, or
by a signal, no Qore code can run any more and queued spans are lost; such a program calls `shutdown()` first.

**`fork()`.** The child drops the queue, the connections and the worker, which belong to the parent, and spans that it
inherited do nothing. It has no provider until it calls `init()` again. Nothing is started in a fork handler
(`design/fork-handlers.md`).

## 10. Metrics and logs

**Metrics.** Counter, up-down counter, gauge and histogram (class names start with `Metric`, as `Qore::Thread::Counter`
exists). Each instrument keeps at most 2000 combinations of attributes; more go into one overflow series.

A program sets the value of a gauge itself. Callbacks that are read at export time are not in the first release: one that
does not return would stop the export and keep the process from ending, as the library waits for its threads.

|!Metric|!Source
|`http.server.request.duration`, `http.client.request.duration`|the points of section 6, for every request, also when it is not sampled
|`db.client.operation.duration`, pool use and wait time|the points of section 6 and `getUsageInfo()`
|threads, memory, async I/O operations, handler pool|existing functions
|spans dropped, export failures|the module

**Prometheus.** `PrometheusHandler`, a handler for `HttpServer`, gives the same metrics in the Prometheus text format.
It needs no collector and no exporter thread. It has no authentication of its own: the program binds it to a private
address or gives it an authenticator, and the documentation says so first.

**Logs.** `LoggerEvent` captures the trace ID and span ID when it is created, as an appender may format it on another
thread. `LoggerLayoutPattern` gets a conversion for each. An appender that sends logs with OTLP follows after the
first release: programs that already collect log files need only the IDs.

## 11. Relation to qore#9838

qore#9838 wants a record of every physical attempt of an LLM call, for accounting. The spans of section 6 come from
the same points in the connection manager, so both should use one event there. Telemetry does not replace that record:
spans can be sampled or dropped, and qore#9838 requires that nothing unobserved is reported as "did not happen".

## 12. Phases and tests

|!Phase|!Content|!Done when
|0|trial: native context and queue, one HTTP server and client path, a provider that stores in memory and one whose transport stalls but can be cancelled, start and end of the provider including `exit()` and `fork()`|the costs below are measured, and the process ends cleanly while the collector does not answer
|1|context on all hand-offs, API, HTTP server and clients, module with OTLP traces, trace IDs in logs|a trace through a Qore service, a service in another language and back is complete in a collector
|2|SQL spans; the telemetry text of `SqlUtil`; audit of drivers and modules|the same trace shows its statements, and the test for secrets finds none for every operator of `SqlUtil`
|3|metrics, OTLP metrics, `PrometheusHandler`|a Prometheus server reads the endpoint
|4|LLM and MCP spans, marked experimental|the conventions for these are still in development and may change

Each phase is useful by itself and is merged by itself. Metrics do not need the trace context, so phase 3 can run
beside phase 2. If 3.1 gets short of time, `PrometheusHandler` is the first to move, as OTLP metrics reach Prometheus
through a collector.

**Costs** to be measured in phase 0, as median and 99th percentile, with allocations and throughput, also under full
load and without a collector. The targets are estimates until then:

- no provider: one atomic load at each point, and no measurable change in the HTTP and SQL benchmarks;
- not sampled: under 1 us per point;
- sampled: under 5 us per span on the thread of the request, recorded natively, which is far below the cost of a request
  that runs a handler.

**Tests:** each hand-off of section 4 with two concurrent traces that must not mix; exceptions through every scope;
the W3C trace-context test suite; a real collector in CI; all execution modes and compiled programs; restricted code
against each rule of section 8, also with a span object passed by trusted code; a late completion after a
cancellation; a response replaced by a filter; a request of restricted code that ends on a trusted thread; SQL changed
by a callback; a test for each row of section 7 that looks for a known secret in everything that is exported; the end
of the process with a full queue and during a collection of metrics; `fork()`; a collector that is slow, absent or returns errors; valgrind and
ThreadSanitizer.

## 13. Decisions

All were decided by David Nichols on 2026-12-25.

|!#|!Question|!Answer
|1|API in libqore, SDK in a separate module?|yes
|2|Which phases belong to 3.1?|0 to 3; phase 4 if the conventions allow
|3|Default for an incoming `traceparent`|`continue`, with a limit for the sampled flag
|4|Record SQL text by default?|yes; private data is meant to be bound with `%v` (section 7)
|5|Names: module `OpenTelemetry`, namespace `Qore::Telemetry`|yes
|6|Record the text of `execRaw()` and `prepareRaw()`, which cannot bind values?|no, only with an option
|7|May restricted code record telemetry of its own?|no, unless the host allows it for a sandbox

## 14. Not checked

- Which drivers and library modules other than `SqlUtil` put values into SQL text (phase 2). The statements in section 7 were
  printed with SQLite only.
- The cost inside libqore; only recording in Qore code was measured.
- The full list of hand-offs in the asynchronous I/O controller; the poll operations of external modules
  (`grpc`, `nats`, `amqp`, `zmq`) need their own list.
- Export to a real collector.
- Work done by `jni` and `python` module code, which have their own OpenTelemetry libraries with their own context.

## 15. What the reviews changed

**Draft 2.** Both reviewers found that a flush at module unload would block the end of the process, that the HTTP
client had no single point in the connection manager, that SQL in the pool would be counted twice, and that restricted
code could exhaust shared limits. Draft 2 also took over: the data channel for restricted code, the byte limit of the
queue, the error in the sampling limit, the rules for timers, futures, cancellation and reused threads, and raw SQL.

**Draft 3.** The HTTP point moved to the poll operations, as the functions named in draft 2 are stubs of a base class;
the restrictions are captured with the work; the telemetry text is made with the statement and tied to it; the order
at shutdown; and a sentence that contradicted decision 6 is gone.

**After draft 3.** Metric callbacks are left out of the first release, and the time limit includes the end of the worker.

Details for the implementation: publish the attempt token before the protocol can deliver a response, not after
`submitRequest()` returns; make one at submission for programs that use a poll operation directly; keep the original SQL
for the comparison before callbacks run, and test nested scopes; if work belongs to more than one sandbox, apply all their
restrictions, and record nothing if the owner is not clear; remove the exit hook's work after an explicit `shutdown()`.

Not taken over:

- *Ship only tracing and log IDs first, and defer SQL and metrics.* The order is the same, but 3.1 includes them
  (decision 2).
- *Use `link` or `ignore` by default for public servers.* Decision 3 is `continue`; the limits of section 8 and the
  documentation cover public servers.
- *Do not record URL paths and parameter names.* The conventions require `url.path` for servers and `url.full` for clients,
  and spans without them help little. Known tokens in paths are replaced instead, and both can be rewritten or left out.
- *Pass the telemetry text of SQL as a hint of the thread for the next driver call.* The next call can be another one, so
  the hint is tied to its SQL text (section 7).

## 16. References

- OTLP 1.12: <https://opentelemetry.io/docs/specs/otlp/>
- HTTP spans: <https://opentelemetry.io/docs/specs/semconv/http/http-spans/>
- Database spans: <https://opentelemetry.io/docs/specs/semconv/database/database-spans/>
- API and SDK separation: <https://opentelemetry.io/docs/specs/otel/library-guidelines/>
- W3C Trace Context: <https://www.w3.org/TR/trace-context/>
- Generative AI conventions (in development): <https://github.com/open-telemetry/semantic-conventions-genai>
