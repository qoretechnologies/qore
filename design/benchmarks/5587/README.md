# Cost of synchronous Socket calls and ordinary HttpServer handlers (#5587, remainder of #5579)

Measured on a Linux x86_64 release build (`-O3`), 8 I/O threads (`QORE_IO_THREADS=8`), with the `HttpServer`,
`HttpServerAsyncIo` and `HttpServerUtil` modules AOT-compiled (`<Module>-qmod` targets), on 2026-11-06, with the
targeted cancel/close of `AsyncIoControllerPriv` (`getSocketThreadIndexes()`) in place.

## Reproducing

- `socket-loop.qr`: a single-threaded `Socket` accept/recv/send/close loop (1500 requests after a warm-up); prints
  microseconds per request.
  `LD_LIBRARY_PATH=build QORE_IO_THREADS=8 build/qore design/benchmarks/5587/socket-loop.qr`
- `socket-close-loop.qr [<connections>]`: makes the connections of `socket-loop.qr` first and closes them all
  afterwards, and prints the cost of a connect and accept and of the two closes per connection separately
  (`CLOSE_ONLY=1` leaves the closes out of the measurement).  An accept cost about 47,000 user-space instructions,
  of which about 18,000 per pollable object (each `Socket` object and accepted socket) were the SHA-1 digest of its
  I/O identity, which a sequence number replaces now.
- `socket-wait-loop.qr [<round trips>]`: a `Socket` ping-pong between two threads over one connection in which every
  receive waits (each side receives before the other side sends); prints microseconds per round trip;
  `socket-wait-loop.py` is the same loop in Python.  On 2026-11-10, release build: about 50 us, 444,000 user-space
  instructions and 18.4 `futex` calls per round trip (each send and receive goes through the async I/O controller);
  Python about 7.5 us.  `socket-loop.qr`: about 250 us, 1.578 G user-space instructions for the 1500 requests and 65
  `futex` calls per request (2.036 G and 157 after #5613).
- `run-http.sh <keepalive 0|1> <requests>`: an `HttpServer` with a trivial handler in its own process and a client
  loop in another; prints the client's microseconds per request and the server process' CPU time (clock ticks of
  10 ms) read when the client asks it to quit.  Server CPU per request is `(user + sys) * 10000 / (requests + 51)`
  microseconds; a run of one request costs about 17 ticks (start-up, module load and the 50 warm-up requests), which
  is not a per-request cost.
  The server listens on a port of its own and prints it in its `ready <port>` line, which the scripts give to the
  client, so that concurrent runs on a host do not share a server; `HTTP_BENCH_PORT=<port>` makes it listen on a fixed
  port, for `loadgen`.  The server stops once the response to `GET /quit` has been sent (its `after_send` callback):
  `HttpServer::stop()` cancels the sends that are still pending, so stopping the server as soon as the request arrived
  could close the connection before the response was sent, which failed the client with `SOCKET-CLOSED` after all the
  measured requests (#5811); the server now stops once the response has been written to the socket.

Modules loaded from a worktree's `qlib/` run interpreted unless their `-qmod` target is built: the first measurement
of the handler path below (3.3 ms per request) was interpreted and is not what an installed Qore does.

## Numbers

| What | Result |
|---|---|
| `Socket` accept/recv/send/close loop, one thread, new sockets each request | about 280 to 320 us per request (wall), whole-process CPU the same order; Python is about 200 us for the same loop (#5579) |
| `HttpServer`, trivial handler, keep-alive | 1.7 to 1.8 ms of server CPU per request |
| `HttpServer`, trivial handler, new connection per request | 2.4 to 2.6 ms of server CPU per request |
| Same, handler modules interpreted (not representative) | 3.3 ms of server CPU per request |

Server CPU is almost all user time: 98% in the keep-alive case.  A new connection per request adds about 0.7 ms.

## What the profile shows

`perf record` with DWARF call graphs of the server process (keep-alive):

- No function dominates.  About 70% of the samples are in `libqore` runtime helpers (`QoreValue::discard()`,
  `thread_find_lvar()`, `qore_thread_local_storage_get()`, reference counting, allocation), about 8% in the AOT
  `HttpServer` module, and 2% in `HttpServerAsyncIo`.
- Calls between Qore code and AOT code go through the dynamic dispatch (`qore_rt_dot_eval_method_direct_aot_consume_args`,
  `UserVariantBase::evalTiered()`, `try_dispatch_method_fast()`): about 8% inclusive.
- `HttpServer::handleRequest()` is 4% inclusive and `sendReply()` 3%; the I/O thread (`ioThread()`) is 2%.

So the remaining handler cost is spread over many small Qore-level operations per request, not over one hand-off
or one function; reducing it means removing Qore work per request (as the fast routes do) rather than tuning a
single hot spot.

A single synchronous `Socket` call costs two thread switches (command to the I/O thread, result back to the caller);
the loop above makes about 9 such calls per request and about 208 `futex` and 12 `epoll_pwait2` calls.

## Where a handler request spends its time

`HttpServer::HttpListener::processNativeRequest()` on a worker thread, timed in sections (temporary timers, keep-alive,
about 1.1 to 1.4 ms of worker time per request; each timer costs about 5 us itself, so sections below 15 us are noise):

| Section | Per request |
|---|---|
| user handler (`handler.handleRequest()`) | 64 us |
| `sendReply()` | 330 to 380 us, spread evenly: `doResponse()` 80 us, `http_set_reply_headers()` 55 us, response flags 42 us, header merge and canonicalization 33 us, `listener.log()` 26 us |
| `handleRequest()` before the handler: `getContentEncodingPreferences()` | 164 us (23 us with the cache below) |
| `handleRequest()` before the handler: request context setup | 58 us |
| `handleRequest()` before the handler: handler lookup | 68 us |
| `handleRequest()` before the handler: the rest | 100 us (the two `Socket` limit setters are 7 us together; they are not hand-offs) |
| `translateToRequestResult()` | 65 us |
| `processNativeRequest()` outside `handleRequest()` | about 150 us |

The time outside `processNativeRequest()` (I/O thread, `HttpServerAsyncIo`, dispatch) is the remainder of the
1.7 ms.

## Changes and their effect

User-space instructions of the server process per request (`instructions-http.sh`, 800 requests, three runs each,
all within 0.2%; independent of the load of the host):

| Change | Keep-alive | New connection |
|---|---|---|
| before | 8.74 M | 10.83 M |
| `getContentEncodingPreferences()` cached by header value | 7.75 M (-11%) | 9.84 M (-9%) |
| 2026-11-10, #5587 with develop merged (re-measured) | 7.42 M | |
| a listener without a logger of its own builds no message that the server's logger drops (`HttpListener::log()`; the benchmark's server logger is at the ERROR level, so the four INFO messages of each request were built and passed to the server for nothing) | 7.09 M (-4.5%) | |

## Calls that no longer go to the I/O thread

Single-threaded `Socket` accept/recv/send/close loop (`socket-loop.qr`, 1500 requests), release build, 8 I/O threads,
the same binary with each change switched off by a temporary switch.  User-space instructions of the process do not
depend on the load of the host; microseconds per request do (three interleaved repetitions on a loaded host).

| Configuration | User instructions | `futex` calls per request | us per request |
|---|---|---|---|
| neither change | 2.295 G | 211 | 285 to 335 (mean 309) |
| config actions and address information run in the calling thread | 2.114 G (-7.9%) | 191 | within the noise |
| one command cancels and closes | 2.229 G (-2.9%) | 182 | within the noise |
| both | 2.036 G (-11%) | 157 (-26%) | 229 to 274 (mean 251, -19%) |

## Ordinary and inline dispatch of a handler

`http-server.qr` with `HTTP_BENCH_INLINE=1` opts its handler in to inline dispatch (`canHandleInline()`): the
request is answered on the async callback dispatcher worker, with no hand-off to the handler pool and without the
context setup, authentication and logging of `processNativeRequest()`.  User-space instructions of the server process
per request, the same trivial response (`instructions-http.sh`, 800 requests, two runs each, within 0.1%):

| | Ordinary dispatch | Inline dispatch |
|---|---|---|
| keep-alive | 7.77 M | 1.87 M (-76%) |
| new connection per request | 9.85 M | 3.95 M (-60%) |

So about 5.9 M of the 7.8 M instructions of an ordinary request are the handler-pool hand-off, the context setup, and
the request and reply code measured above, not the I/O or the handler.  A handler that can opt in (it needs no
request context, authentication or logging, and does not block) is four times cheaper than the same handler
dispatched normally; a route registered with `addFastRoute()` is cheaper still (about 8 us of server CPU per request,
`design/http-server-fast-routes.md`).

### Measured with callgrind (#5759)

Where `perf stat` cannot count (`kernel.perf_event_paranoid` above 2), the same count comes from callgrind: the server
of `instructions-http.sh` runs under `valgrind --tool=callgrind` instead of `perf stat -e instructions:u`, and the
`summary:` line of its output is the count.  Callgrind's count is lower than `perf stat`'s for the same build (about
4.94 M against 6.37 M per keep-alive request on develop a83f0f9e16): threads run serialized under valgrind, so a wait
does not spin.  It is exact and repeatable to a few hundred instructions per request, so changes are compared with
it, never with figures of `perf stat`.  Per request: (count for 400 requests - count for 1) / 399.  With
`--fn-skip='*(*' --fn-skip='qore_rt_*'` (and the allocator and libc string functions) the cost of the runtime helpers
is given to the Qore function that calls them, which gives the cost of each Qore function and source line.

|!Change|!Ordinary, keep-alive|!Inline, keep-alive|!Ordinary, new connection|!Inline, new connection
|develop a83f0f9e16|4.944 M|1.731 M|6.423 M|3.202 M
|`qore_rt_cleanup_run_frame()` skips the empty slots of a frame|4.726 M|1.667 M| |
|no stack-protected frame on the fast path of `qore_rt_decref()` and the reload-chain helpers|4.648 M|1.661 M| |
|the context values of an `Accept-Encoding` value cached with its preferences|4.563 M|1.659 M| |
|the handler list is searched over a list of its values, not a hash iterator object|4.543 M|1.648 M| |
|no search of the dynamic handlers of a server that has none|4.479 M|1.646 M|5.903 M|3.069 M

Ordinary dispatch then costs 2.72 times inline dispatch for a keep-alive request and 1.92 times for a new connection.
Where the 2.83 M instructions of the difference go (keep-alive, per request, from the callgrind profiles of both):

|!Part|!Instructions|!In inline dispatch
|the hand-off to the handler pool: `submitDispatchToHandlerPool()`, the pool task (`dispatchTaskRunner()`, `runDispatchPoolTask()`, `runDispatchBody()`) and the request's closure|0.29 M|no
|the request context: `onHttpRequest()` (`getContextTemplate()`) and `processNativeRequest()` outside `handleRequest()`, with `setupRequestHead()`, `maskRequestPath()`, `getSessionToken()` and `translateToRequestResult()`|0.81 M|no
|`handleRequest()` without the handler: the request checks, the encoding, size and rate settings of the context, the handler lookup, the handler's `preprocessRequest()` and `authenticateRequest()`, the body read (`getRequestBody()`), the thread-local data of the handler|1.06 M|no
|`sendReply()`: the response checks, the header merge and canonicalization, `http_set_reply_headers()`, `doResponse()`|0.74 M|no
|the handler: `AbstractHttpRequestHandler::handleRequest()` and the handler's own code, against `processInlineRequest()` with `handleInlineRequest()`|+0.01 M|its own
|the inline check that fails (`tryInlineRequest()`), against the one that succeeds (without `processInlineRequest()`)|-0.03 M|yes
|the shared code below, which runs a little differently (the rest)|-0.05 M|yes

Both paths share the I/O (about 0.2 M), `handleConnectionResult()` and `handleHeaderComplete()` on the dispatcher
worker (0.44 M to 0.50 M without the inline check) and `handleRequestResult()` (about 0.49 M).  So the difference is the
hand-off (about 10%) and the work that inline dispatch skips by design: the request context, the checks,
authentication and logging of `handleRequest()`, and the reply code of `sendReply()` (about 90%).  No function
dominates it: about 130 calls of Qore functions and methods and 60 of pseudo-methods per request each cost thousands
of instructions in the runtime (argument binding, local variables kept on the runtime stack, the cleanup of the
frame); a trivial function such as `http_get_field()` costs about 5,700 instructions, a pseudo-method of a value of
no declared type (`x.typeCode()`) about 3,000, and a reference argument (`\cx`) bound to a typed parameter about
5,800.

## Locks on the fast-route path

Before the change the I/O thread took five short mutexes for every fast-route request (the socket's context pointer, the
context, the route table, a slot, and the per-response cache of the serialized response, which also built a string under
its lock once a second), and a change of the routes copied the whole table under the lock the I/O threads take.  Now the
state is published with hazard pointers (`HttpFastPublished`) and the serialized responses are cached per thread, so the
I/O thread takes no lock (`design/http-server-fast-routes.md`, "Publishing state without a lock").

Method: `HTTP_BENCH_FAST=1 HTTP_BENCH_PORT=38765 design/benchmarks/5587/run-http.sh ...` serves `GET /` from a fast
route; `loadgen.c` (build with `gcc -O2 -pthread -o loadgen loadgen.c`; `loadgen 38765 <threads> <requests per thread>`)
sends keep-alive requests from many threads, far more load than the Qore client can. The same `qore` executable ran with
the `libqore` from before the change and with the new one (the executable has a `RUNPATH`, so `LD_LIBRARY_PATH` selects
the library). The futex waits of the server process are counted with `strace -f -e trace=futex` over the requests (the
traced run is slower).

|!Measure|!Before|!After
|futex waits per 64,000 requests, 4 and 8 I/O threads (three runs each, interleaved)|749 to 1130 (mean about 900)|302 to 405 (mean about 350)
|requests per second, 16 load threads, no tracing (three runs each; the host was loaded, so about 15% noise)|4 I/O threads: 396,000; 8: 612,000|4 I/O threads: 414,000; 8: 573,000
|user-space instructions of the server per request|about 14,060|about 14,020

The remaining waits are not from this path (the accept of the 16 connections and other threads).  The throughput did not
change within the noise, as the old mutexes were short and uncontended; the change makes the guarantee that an I/O thread
does not wait for a thread that changes the routes, and removes the table copy under the I/O threads' lock.

