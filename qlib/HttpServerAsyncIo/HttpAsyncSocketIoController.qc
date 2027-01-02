# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpAsyncSocketIoController.qc HTTP-aware async I/O controller

/* HttpAsyncSocketIoController.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! Main namespace
public namespace HttpServerAsyncIo {

#! HTTP connection state
public enum HttpConnectionState : string {
    #! Idle keep-alive connection
    Idle = "idle",
    #! Combined idle + header read (HTTP/1.x keep-alive optimization)
    KeepAlive = "keep_alive",
    #! Reading HTTP headers
    ReadHeader = "read_header",
    #! SSL/TLS handshake in progress
    SslHandshake = "ssl_handshake",
    #! Server-Sent Events streaming
    Sse = "sse",
    #! WebSocket bidirectional communication
    WebSocket = "websocket",
    #! HTTP/2 multiplexed connection
    Http2 = "http2",
    #! HTTP/2 sending response (async send via I/O thread)
    Http2Sending = "http2_sending",
    #! Fused send response + idle wait + read next header (HTTP/1.x keep-alive optimization)
    SendAndReadHeader = "send_and_read_header",
    #! HTTP/3 multiplexed connection over QUIC
    Http3 = "http3",
    #! HTTP/3 sending response
    Http3Sending = "http3_sending",
    #! Sending HTTP/1.x InputStream response + idle wait + read next header
    SendStreamAndReadHeader = "send_stream_and_read_header",
    #! Sending HTTP/1.x InputStream response (no keep-alive, close after send)
    SendStreamResponse = "send_stream_response",
    #! Waiting to send a delayed HTTP/1.x response
    ResponseDelay = "response_delay",
    #! Reading HTTP/1.x request body (Content-Length or chunked)
    ReadBody = "read_body",
    #! Closing an HTTP/1.x connection after its last response: waiting for the client to close its side
    LingeringClose = "lingering_close",
}

#! HTTP poll operation type
public enum HttpPollType : string {
    #! Accept new connection
    Accept = "accept",
    #! SSL/TLS handshake
    Ssl = "ssl",
    #! Idle keep-alive monitoring
    Idle = "idle",
    #! Combined idle + header read (HTTP/1.x keep-alive)
    KeepAlive = "keep_alive",
    #! HTTP header reading
    Header = "header",
    #! Server-Sent Events
    Sse = "sse",
    #! WebSocket
    WebSocket = "websocket",
    #! HTTP/2
    Http2 = "http2",
    #! HTTP/3
    Http3 = "http3",
}

#! HTTP version mode
public enum HttpVersionMode : string {
    #! Auto-negotiate (default)
    Auto = "auto",
    #! HTTP/1.0
    Http10 = "1.0",
    #! HTTP/1.1
    Http11 = "1.1",
    #! HTTP/2.0
    Http20 = "2.0",
    #! HTTP/3.0
    Http30 = "3.0",
    #! HTTP/2 cleartext (prior knowledge)
    H2c = "h2c",
    #! HTTP/3 over QUIC (UDP)
    H3 = "h3",
}

#! HTTP-aware async I/O controller for managing HTTP connections
/** This controller manages HTTP connections through their lifecycle:

    1. Accept new connections (with optional SSL)
    2. Read HTTP headers
    3. Dispatch to target callback
    4. Manage idle keep-alive connections
    5. Handle streaming protocols (SSE, WebSocket)

    All I/O polling is delegated to an
    @ref AsyncSocketIo::AsyncSocketIoController "AsyncSocketIoController" instance, using callback-based result delivery for
    efficient state machine transitions without a separate I/O thread.

    Multiple HttpServer instances can share a single controller for efficient
    resource usage across many listeners.

    The controller uses a callback pattern to notify the target about HTTP events.
    Implementations of @ref HttpAsyncTarget handle the actual request processing.

*/
public class HttpAsyncSocketIoController {
    public {
        #! Maximum concurrent accept operations per listener
        /** Multiple concurrent accept poll operations are supported on the
            same listener socket, reducing connection backlog during high
            connection rates.
        */
        const DefaultAcceptOps = 2;

        #! The most errors of an HTTP/3 listener's operation that are logged as errors in one series
        const MaxH3LoggedErrors = 16;

        #! Timeout for synchronous poll loops (e.g., HTTP/2 response send on handler thread)
        const SyncPollTimeout = 30s;
    }

    private:internal {
        #! the trace switch of the environment, read when the module is loaded: the environment is external
        #! information that the code calling the module may not read (qore#9153)
        static bool accept_trace = boolean(getenv("QORE_HTTP_ACCEPT_TRACE"));

        #! the trace switch of the async I/O of the environment, read when the module is loaded (see accept_trace)
        static bool asyncio_trace = boolean(getenv("QORE_ASYNCIO_TRACE"));

        #! the test hook that the completion of a lingering close calls (see dbgSetLingeringCloseHook()): not readable
        #! by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_lingering_close_hook;

        #! the test hook that startDrain() calls after its snapshot of the connections, before it stops accepting (see
        #! dbgSetDrainSnapshotHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController)> dbg_drain_snapshot_hook;

        #! the test hook that the destructor calls first (see dbgSetDestructorHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController)> dbg_destructor_hook;

        #! the test hook that the completion of an accept calls before the connection is registered (see
        #! dbgSetAcceptHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_accept_hook;

        #! the test hook that the stop of the accepts of a listener whose async target or listening socket was deleted
        #! calls before it claims the listener (see dbgSetDeletedStopHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string, int)> dbg_deleted_stop_hook;

        #! the test hook that an HTTP/1.1 dispatch on the handler pool calls after its result was handled, before the
        #! dispatch ends (see dbgSetDispatchResultHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_dispatch_result_hook;

        #! the test hook that endRunningDispatch() calls before it ends a dispatch on an error path (see
        #! dbgSetRunningDispatchEndHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_running_dispatch_end_hook;

        #! the test hook that a completion of an HTTP/3 listener's operation calls where the controller can find its
        #! target deleted (see dbgSetH3TargetHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string, string)> dbg_h3_target_hook;

        #! the test hook that an HTTP/1.1 completion calls before it updates the connection's entry, which another
        #! thread can have removed since the completion read it (see dbgSetConnectionUpdateHook()): not readable by
        #! subclasses
        static *code<nothing(HttpAsyncSocketIoController, string, string)> dbg_conn_update_hook;

        #! the test hook that a stop calls at its phases (see dbgSetStopPhaseHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_stop_phase_hook;

        #! the test hook that getPoolStopWait() calls right after signaling done (see dbgSetPoolStopDoneHook())
        static *code<nothing()> dbg_pool_stop_done_hook;

        #! the test hook that startStreamsClosed() calls in its background thread (see dbgSetStreamsClosedHook())
        static *code<nothing()> dbg_streams_closed_hook;

        #! if True, a stop does not start the thread that stops the handler pool, as if no thread could be started
        #! (see dbgSetFailPoolStopThread()): not readable by subclasses
        static bool dbg_fail_pool_stop_thread = False;

        #! the test hook that the submission of a connection operation calls after its stopping check, before the
        #! operation is submitted (see dbgSetConnectionSubmitHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController, string)> dbg_connection_submit_hook;

        #! the test hook that a stop calls when it waits for the submissions of connection operations that passed
        #! their stopping check (see dbgSetStopSubmitWaitHook()): not readable by subclasses
        static *code<nothing(HttpAsyncSocketIoController)> dbg_stop_submit_wait_hook;

        #! the test hook that the runner of a task of submitToHandlerPool() calls when its run raised an exception,
        #! before the pool's task error callback runs (see dbgSetHandlerTaskErrorHook()): not readable by subclasses
        static *code<nothing(string)> dbg_handler_task_error_hook;

        #! the test hook that a submission of a connection operation calls when it is refused after its count was
        #! released (see dbgSetSubmissionRefusedHook()): not readable by subclasses
        static *code<nothing(string, bool)> dbg_submission_refused_hook;

        #! the test hook that drainServerResumes() calls after drainPendingServerResumes() returns and before
        #! acquiring resume_notifier_lock to re-arm the notifier (see dbgSetServerResumeDrainHook()): not readable by
        #! subclasses
        static *code<nothing(HttpAsyncSocketIoController)> dbg_server_resume_drain_hook;

        #! The submissions of connection operations that passed their stopping check and have not been made yet
        /** A stop waits for them after it sets its flag, before it cancels the connections' operations, so that an
            operation is either refused by the check or submitted before the cancellation (qore#8097)
        */
        Counter submitting();

        #! Thread pool configuration for recreation after stop(); internal, as it selects functionality such as the
        #! reverse lookup of peers (qore#7056)
        hash<auto> pool_opts;

        #! The masking of the query values of the request targets that the diagnostics log
        /** Replaced as a whole, so that a reader gets a consistent copy (see setRequestQueryLogMasking())
        */
        HttpQueryLogMask query_log_mask();

        #! the key of this controller's registration in Priv::HttpTargetRegistry (see replaceDestroyedTarget(),
        #! qore#8116)
        *string target_registry_key;
        #! the key of the controller's entry in Priv::ControllerExitStops
        *string exit_stop_key;

        #! the target that takes the place of a destroyed target in the entries of connections (see
        #! replaceDestroyedTarget(), qore#8116); created when a target is first replaced
        *Priv::DeletedTargetRefusal destroyed_target_refusal;

        #! default maximum number of chunks buffered in a server-owned HTTP/2 request body Queue (qore#9767)
        /** Bounded queues are supported without blocking the I/O thread (qore#5859): when full, the I/O thread holds
            at most one pending chunk and withholds HTTP/2 stream flow-control credit until the handler reads.
        */
        const DefaultMaxBodyQueueSize = 64;

        #! maximum number of chunks buffered in a server-owned HTTP/2 request body Queue (default 64; -1 = unlimited)
        int max_body_queue_size = DefaultMaxBodyQueueSize;

        #! host-authority capabilities captured at construction when created by trusted (non-sandboxed) code,
        #! so registering/cancelling the server-owned body Queue and resuming connection ops from sandboxed handlers
        #! run with the server's own authority rather than tainting the connection with the handler's sandbox
        #! (qore#9767); none of these closures captures self (no reference cycle)
        *code<nothing(Http2PollOperation, int, Queue)> server_register_body_queue_call;
        *code<nothing(Queue, string, string)> server_cancel_body_queue_call;
        *code<nothing(HttpAsyncSocketIoController, AbstractPollOperation, string, string)> server_resume_multiplexed_call;

        #! Protects @ref resume_notifier and @ref resume_notifier_owner (qore#9767)
        Mutex resume_notifier_lock();
        #! Pending host-provenance resumes enqueued by sandboxed handlers (qore#9767)
        Queue pending_server_resumes();
        #! Lazy host-submitted EventNotifier that runs @ref drainServerResumes() on the host callback dispatcher
        #! so resubmitting a multiplexed poll op from a sandboxed handler never captures the handler's governing
        #! sandbox (qore#9767)
        *EventNotifier resume_notifier;
        #! Owner key of the active @ref resume_notifier poll operation
        *string resume_notifier_owner;
    }

    private {
        #! The HTTP/2 and HTTP/3 connections closed most recently, with why (qore#7443); see getRecentConnectionCloses()
        list<hash<auto>> recent_closes = ();

        #! Protects @ref recent_closes
        Mutex recent_closes_lock();

        #! Protects lazy creation of per-stream @ref Priv::StreamListenerSlot instances
        Mutex stream_slot_init_lck();
    }

    private {
        #! Lock for atomic operations — RWLock allows concurrent read-only access
        /** @anchor httpasyncio_lock_pin
            Every method that locks this lock, or the controller's other locks (\c recent_closes_lock,
            \c accept_submit_m, \c persistent_queue_mutex), pins it in a local first:
            @code
            RWLock m_pin = m;
            @endcode

            The controller's methods run in the threads of its I/O callbacks, timers and handler pool, and the
            controller can be deleted (explicitly with @c delete, or by its owner dropping the last reference) while
            one of them is inside it.  %Qore frees an object's members only @b after its destructor returns: a thread
            that waits for the lock while the destructor's stop() holds it gets it when the stop releases it, and the
            member cleanup that follows deleted the lock while that thread held it, which raised \c "LOCK-ERROR: TID N
            deleted RWLock object while TID M was holding the lock" in the thread that deleted the controller
            (qore#8166).  The lock guards (@ref Qore::Thread::AutoWriteLock "AutoWriteLock" and the others) reference
            only the lock's private data, not the lock object.

            With the pin, the member cleanup leaves the lock object to the method, which deletes it when it returns,
            after the lock was released; a member access that the method makes after the cleanup raises
            \c OBJECT-ALREADY-DELETED, and its lock guard releases the lock while it unwinds.  A lock that is taken
            with @ref Qore::Thread::AutoLock "AutoLock" (not @c lock() and an @c on_exit @c unlock()) is released also
            when the member that names it is gone.  A lock that is taken and released by hand (the dispatch in
            handleHeaderComplete() and handleBodyComplete(), where a guard would cost every request, qore#8005) is
            taken, released and tested through the pin, so that the method's error path releases it also when the
            controller was deleted while the thread waited for it (\c HttpCompletionLockLifetime.qtest).  This is the
            idiom of \c PollingConnectionMonitor (in the
            ConnectionProvider module); no blocking wait in the destructor replaces it, as the destructor can run in a
            thread of the controller's own callbacks.

            The pin relies on a local variable keeping its value until the end of its scope, also when it is not read
            again, in every execution mode; \c HttpServerControllerLockLifetime.qtest checks it.  A pin is taken where
            the lock is taken: a method that locks only in a branch or in a closure pins there, so that the paths that
            do not lock pay nothing.
        */
        RWLock m();

        #! Logger
        *LoggerInterface logger;

        #! Async I/O controller for all operations
        AsyncSocketIoController controller;

        #! Thread pool for request handler dispatch
        Priv::HttpHandlerPool handler_pool;


        #! The time allowed for an I/O operation of a connection (the \c io_operation_timeout option)
        date io_operation_timeout;

        #! The maximum size in bytes of a request header and of a chunked body trailer section (the
        #! \c max_header_size option; 0 = the default of the socket)
        int max_header_size = 0;

        #! Shutdown flag; prevents handler tasks from submitting new operations during stop()
        bool stopping = False;

        #! The listeners that removeListener() has removed, by the hash that their connections are matched with
        /** Each value is a weak reference to the listener, which is matched by identity: an entry matches only while
            its listener exists, which it does for as long as a connection of the listener can exist, as a
            connection holds its listener; an entry whose listener is gone matches nothing, and is purged by the next
            removal or check that finds no listener left (listenerRemoved()).  A connection whose operation is
            submitted after the removal took its snapshot of the listener's connections - the request of an SSE
            stream that returns then, for example - is ended when it is submitted (qore#5991).
        */
        hash<auto> removed_listeners;

        #! True while \c removed_listeners may have an entry whose listener exists, or while the controller is stopped
        #! (from stop() until start()), as a stop removes the entries of all connections (qore#8128); read before the
        #! lock is taken on every submission and dispatch, so that a server that has removed no listener (or none that
        #! still exists) pays nothing
        bool have_removed_listeners;

        #! True after stop() has been called; prevents new listeners from being added
        bool has_been_stopped = False;

        #! True if the handler pool has been stopped and needs recreation in start()
        bool pool_stopped = False;

        #! The number of stops of the controller after it was stopped (see stop(), qore#8088)
        int repeated_stops = 0;

        #! True while a stop of the running controller runs; a stop that starts then joins it (see joinStop(),
        #! qore#8109)
        bool stop_running = False;

        #! Signaled, with \c m held, when the stop that runs ends (see stop_running)
        Condition stop_cond();

        #! The number of tasks of the handler pool that wait for the stop that runs (see beginTaskStopWait())
        int stop_task_waiters = 0;

        #! The wait of the stop that runs for the handler pool, which a task that waits for the stop releases (see
        #! waitPoolStop())
        *Priv::HttpPoolStopWait pool_stop_wait;

        #! The TID of the thread that runs the destructor, if it runs (see joinStop())
        *int destructor_tid;

        #! The TID of the thread that runs the stop of the running controller while \c stop_running is set (see
        #! joinStop())
        *int stop_tid;

        #! The number of starts of the controller; a stop that joins a stop in progress stops the controller again if
        #! it was started after the stop in progress started (see joinStop())
        int start_gen = 0;

        #! The number of starts of the controller when the stop that runs (\c stop_running) started (see joinStop())
        int stop_gen = 0;

        #! True while the stop that runs stops the handler pool in its own thread, as no thread could be started for
        #! it: a task of the pool that would wait for the stop cannot (see waitPoolStop())
        bool pool_wait_direct = False;

        #! True while the server or a listener drains: from startDrain() or startListenerDrain() until the
        #! controller stops
        /** Every write of a connection's entry tests only this flag (see withDrainToken()), so that a server that
            does not drain pays nothing more; whether the connection's own drain runs is decided with drainsConn()
        */
        bool draining = False;

        #! True from startDrain() until the controller stops: no new connection or request is taken, and each
        #! connection closes when it has answered the requests that it has (see design/http-server-drain.md)
        bool server_draining = False;

        #! The number of listeners whose drain has started (see startListenerDrain(), qore#7692)
        int listener_drains = 0;

        #! The drain states of the registered listeners: listener hash (the key of #listeners) -> state (qore#7692)
        /** Kept out of the listeners' registrations and the connections' entries, which are copied on every request: a
            connection's listener is found by its \c listener member on the paths of a drain (see
            stateOfListenerUnlocked()), and the dispatch Counter of a request by its listener
            (@ref HttpServer::HttpListenerInterface::getDispatchCounter() "HttpListenerInterface::getDispatchCounter()")
        */
        hash<string, HttpListenerDrainState> listener_states = {};

        #! The drain states of the connections whose \c listener member is not the listener that accepted them (the
        #! WebSocket connections, whose member is the listener's view for its handlers): connection key -> state
        hash<string, HttpListenerDrainState> conn_states = {};

        #! Pending per-listener shared connection counters registered right before addListener()/addQuicListener()
        hash<string, HttpConnectionLimit> pending_conn_limits = {};

        #! Connection slots temporarily held while an HTTP/1.1 request is dispatched outside connections{}
        hash<string, hash<auto>> in_flight_slots = {};

        #! Monotonic dispatch sequence ID for in_flight_slots ownership matching
        int in_flight_seq = 0;

        #! The open event streams of the HTTP/2 and HTTP/3 connections: connection key (for HTTP/3: the listener's
        #! entry) -> stream object's hash -> weak reference to the stream; an HTTP/1.x stream is its connection's
        #! operation (qore#9937)
        hash<string, hash<string, *AbstractSseConnection>> sse_streams = {};

        #! The number of HTTP/3 listeners that stopped accepting and whose operation has not ended yet (see
        #! HttpListenerDrainState::h3_token)
        int h3_stop_tokens = 0;

        #! Counts the connections that a drain waits for: one per live drain token (see HttpDrainToken)
        Counter drain_conns();

        #! Counts the HTTP/1.1 requests dispatched to a handler; such a connection has no entry until its result
        Counter dispatch_count();

        #! The drain tokens of the HTTP/3 listeners: listener hash -> token, released when the listener's operation
        #! ends after its last session has been drained
        hash<string, HttpDrainToken> h3_drain_tokens = {};

        #! The memory that the bodies collected for requests that are not dispatched yet use
        Priv::DeferredBodySizes deferred_bodies();

        #! The requests of each HTTP/2 and HTTP/3 connection that have a handler thread or wait for one
        /** Kept when the controller is started again, as handlers of the previous run can still count
        */
        Priv::HttpConnectionPlaces places;

        #! The most handler threads of an HTTP/2 or HTTP/3 connection whose listener has no limit of its own; 0 = none
        int max_connection_handler_threads;

        #! The memory of all HTTP/1.x bodies that are read, or wait for a handler thread, after their first part
        HttpServer::PendingRequestBodies pending_bodies();

        #! True if the number of handler threads has a limit, so that a request can wait for one
        bool handler_threads_limited = False;

        #! The requests that wait for a handler thread; none if their number has no limit
        *Priv::HttpWaitingRequests waiting_requests;

        #! The listeners that accept no new connection or session, as their stop has started: listener hash -> True
        /** Set by stopAccepting(), removed by removeListener(); their connections in progress are served (qore#7690)
        */
        hash<string, bool> stopped_accepting = {};

        #! Serializes the submission of an accept operation with stopAccepting()
        /** A replenishing accept operation checks stopped_accepting and is submitted under this lock, and
            stopAccepting() cancels the accept operations and closes the listening socket under it after it has set
            stopped_accepting, so no accept operation is submitted after the cancel or for a closed socket (qore#7690);
            never acquired with #m held.  A dispatcher worker that replenishes an accept operation while a listener's
            stop holds it waits for that cancel and close, which take no lock that the worker holds and wait only for
            the I/O threads, which never take it
        */
        Mutex accept_submit_m();

        #! Registered listeners: listener unique hash -> listener info
        hash<string, hash<HttpListenerInfo>> listeners;

        #! QUIC HttpListener wrapper unique hash -> UDP listener unique hash
        hash<string, string> quic_listener_hash_by_http_listener;

        #! Active connections: socket unique hash -> connection info
        /** Each entry is assigned with the opaque reference operator \c "@=": the controller owns it as
            normally, but the collector does not follow it.  Every request writes to this hash, and each write
            starts a scan at the controller that walks the hashes it holds; with ordinary references it walked
            every open connection's entry, so the work of every request grew with the number of open
            connections.  An entry can lead back to the controller - through its listener, when a handler
            refers to the server, for example - but the controller removes an entry when its connection is
            closed and removes them all in stop(), so this edge can hold such a cycle only while the connection
            is registered, when the cycle is in use anyway; an entry's own objects are still collected by the
            scans that start at them.  Every write to an entry must use \c "@=": a value written with \c "="
            is an ordinary reference again.
        */
        hash<string, hash<HttpActiveConnectionInfo>> connections;

        #! Non-blocking delayed responses pending on the shared controller timer
        hash<string, hash<HttpDelayedResponseInfo>> delayed_responses = {};
        int delayed_response_seq = 0;

        #! Listener accept operation counters
        hash<string, int> accept_counts;
        int accept_seq = 0;

        #! The accept errors in a row of each listener, and the delay of the next accept operation after them
        /** Protected by #m; see handleAcceptResult() (qore#8029)
        */
        HttpAcceptErrorBackoff accept_backoff();

        #! The errors of the operation of each HTTP/3 listener that were logged in the current series of errors
        /** Protected by #m; at most #MaxH3LoggedErrors for a listener; see handleH3OperationError()
        */
        hash<string, hash<string, bool>> h3_logged_errors;

        #! The failed TLS handshakes of each listener, for the level at which each one is logged
        /** Protected by #m; see handleSslResult() (qore#9470)
        */
        HttpHandshakeFailureLog handshake_failures();

        #! The IDs of the timers that delay the accept operations of each listener (listener hash -> set of timer IDs)
        /** A timer is recorded when it is added, and forgotten when it fires or is canceled with its listener's stop,
            its removal or the controller's stop; protected by #m (qore#8029)
        */
        hash<string, hash<string, bool>> accept_timers;

        #! The number of the last listener registration, which identifies a registration (see HttpListenerInfo)
        int registration_seq = 0;

        #! Queues for persistent HTTP connections keyed by socket/session unique hash
        /** When a handler opts into persistence for a connection, the handler
            pool thread enters a dedicated loop and registers a Queue here. Subsequent
            requests on the same connection are routed to the Queue instead of dispatching
            to a new pool thread, ensuring thread affinity for thread-local resources
            (e.g., database transactions).

        */
        Mutex persistent_queue_mutex();
        #! Persistent queues keyed by connection unique hash
        hash<string, hash<auto>> persistent_queues;
        #! The keys of the persistent queues by their session tokens (see getSessionToken())
        /** Guarded by persistent_queue_mutex like @ref persistent_queues
        */
        hash<string, string> persistent_session_tokens;
        # Pending and registered HTTP/1 attempts, under persistent_queue_mutex. A close creates one completion
        # counter shared by all callers; only the request's owner thread signals completion after cleanup.
        hash<string, hash<auto>> session_attempts;
        hash<string, string> pending_attempts_by_key;
    }

    private:internal {
        #! The callback that gets the messages instead of the logger, and its level (see setLogCallback())
        *hash<auto> log_callback;

        #! Known only to this object, which reads the log values of the requests with it (see HttpRequestLogContext)
        object log_context_key = new Mutex();

        #! True if the log() of the object is this class's, so that logIntern() calls logImpl() directly
        /** A subclass can reimplement log(), which then gets every message of the controller as it is; an object
            whose log() is this class's (of this class, or of a subclass that does not reimplement it) is logged with
            logImpl() directly, with no argument list.  The class that declares the object's log() is found with
            reflection, when the object is created; if it cannot be found, log() is called
        */
        bool own_log;

        #! The secret of the session tokens of this controller (see getSessionToken()), as hex digits
        /** Random for each controller, so a token cannot be computed from the connection's internal key without the
            controller, which handlers do not get, and a token of one server means nothing to another
        */
        string session_token_secret = get_random_bytes(32).toHex();
    }

    public {
        #! The prefix of a session token (see getSessionToken())
        const SessionTokenPrefix = "st1-";
    }

    private:internal {
        #! beginTaskStopWait(): the caller is not a task of the handler pool
        const TaskNone = 0;
        #! beginTaskStopWait(): the caller is a task of the handler pool that waits for the stop
        const TaskWaits = 1;
        #! beginTaskStopWait(): the caller is a task of the handler pool, which the stop that runs waits for in its own
        #! thread (see waitPoolStop())
        const TaskCannotWait = 2;

        #! stopIntern(): the stop stopped the running controller
        const StopRan = 0;
        #! stopIntern(): the controller was stopped already
        const StopRepeated = 1;
        #! stopIntern(): the stop joined a stop of the running controller in another thread
        const StopJoined = 2;
    }

    #! Creates the HTTP controller with an explicit I/O controller
    /** @param controller the shared async I/O controller to delegate polling to
        @param logger optional logger interface for debugging
        @param opts optional configuration options:
        - \c max_handler_threads: maximum number of handler threads (default 0 = unlimited); a thread taken out of
          the pool with detachHandlerThread() does not count against it
        - \c max_connection_handler_threads: the most requests of one HTTP/2 or HTTP/3 connection that have a handler
          thread at a time, for a listener without a value of its own; the next ones wait (default
          @ref HttpServer::DefaultMaxConnectionHandlerThreads "DefaultMaxConnectionHandlerThreads"); 0 means no limit;
          see @ref httpserverasyncio_connection_threads
        - \c max_waiting_requests: the maximum number of requests that wait for a handler thread if
          \c max_handler_threads is set (default: 16 for each handler thread, at least 1024; 0 = no limit); another
          request is answered with 503 (Service Unavailable); see getWaitingRequestInfo()
        - \c min_idle_handler_threads: minimum idle handler threads (default 0)
        - \c max_idle_handler_threads: maximum idle handler threads (default 0)
        - \c lingering_close_timeout: the maximum time to wait for an HTTP/1.x client to close its side of the
          connection after the last response (default @ref DefaultLingeringCloseTimeout); 0 closes the connection
          immediately; see @ref lingeringClose()
        - \c peer_hostname_lookup: if @ref True "True", the reverse DNS lookup of each client address is started when
          the connection is accepted and is set in the \c "peer-info-future" key of the connection context (default
          @ref False "False")
        - \c io_operation_timeout: the time allowed for an I/O operation of a connection: the TLS handshake of a
          connection to an HTTPS listener, reading the first request of a connection, reading a request header
          after the idle time (\c ttl) of a keep-alive connection, and waiting for progress sending an HTTP/1
          response (default @ref AsyncSocketIo::AsyncSocketIoController::DefaultIoOperationTimeout "AsyncSocketIoController::DefaultIoOperationTimeout"); must be greater than zero
        - \c request_query_log_mask: a @ref HttpServer::HttpQueryLogMask "HttpQueryLogMask" object: how the
          query values of the request targets that the diagnostics log are masked (default: the values of parameters
          with a sensitive name; see @ref httpserverutil_query_log_masking)
        - \c max_body_queue_size: maximum number of inbound HTTP/2 DATA chunks buffered in the controller's
          server-owned request body @ref Qore::Thread::Queue "Queue" returned by \c open_body_queue (default
          @ref DefaultMaxBodyQueueSize = 64; -1 = unlimited; 0 or < -1 raises \c HTTP-SERVER-INIT-ERROR; controller
          option only)

        @throw HTTP-SERVER-INIT-ERROR \c io_operation_timeout is not greater than zero, or
        \c max_connection_handler_threads or \c max_waiting_requests is negative
    */
    constructor(AsyncSocketIoController controller, *LoggerInterface logger,
            hash<auto> opts = {}) {
        @assert(controller, "controller cannot be null");
        # the creator of the controller gets its internal calls; they are not kept in the options (qore#7011)
        *code internal_calls_receiver = remove opts.internal_calls_receiver;
        if (internal_calls_receiver) {
            internal_calls_receiver(getDispatchLoanCalls());
        }
        self.controller = controller;
        self.logger = logger;
        # the class that declares the object's log() (see own_log)
        try {
            own_log = Class::getClass(self).findNormalMethod("log").method.getClass().isEqual(
                Class::forName("HttpServerAsyncIo::HttpAsyncSocketIoController"));
        } catch (hash<ExceptionInfo> ex) {
            own_log = False;
        }
        self.pool_opts = opts;
        if (opts.max_waiting_requests < 0) {
            throw "HTTP-SERVER-INIT-ERROR", sprintf("max_waiting_requests (%d) must not be negative",
                opts.max_waiting_requests);
        }
        handler_threads_limited = opts.max_handler_threads > 0;
        if (handler_threads_limited && opts.max_waiting_requests !== 0) {
            waiting_requests = new Priv::HttpWaitingRequests(opts.max_handler_threads, opts.max_waiting_requests);
        }
        max_header_size = opts.max_header_size ?? 0;
        io_operation_timeout = exists opts.io_operation_timeout
            ? milliseconds(opts.io_operation_timeout)
            : AsyncSocketIoController::DefaultIoOperationTimeout;
        if (io_operation_timeout <= 0s) {
            throw "HTTP-SERVER-INIT-ERROR", sprintf("io_operation_timeout (%y) must be greater than zero",
                io_operation_timeout);
        }
        max_connection_handler_threads = opts.max_connection_handler_threads
            ?? HttpServer::DefaultMaxConnectionHandlerThreads;
        if (max_connection_handler_threads < 0) {
            throw "HTTP-SERVER-INIT-ERROR", sprintf("max_connection_handler_threads (%d) must not be negative",
                max_connection_handler_threads);
        }
        places = new Priv::HttpConnectionPlaces(controller);
        if (opts.request_query_log_mask) {
            query_log_mask = cast<HttpQueryLogMask>(opts.request_query_log_mask);
        }
        self.handler_pool = new Priv::HttpHandlerPool(opts);
        if (exists opts.max_body_queue_size) {
            max_body_queue_size = opts.max_body_queue_size;
            if (max_body_queue_size == 0 || max_body_queue_size < -1) {
                throw "HTTP-SERVER-INIT-ERROR", sprintf("max_body_queue_size (%d) must be positive or -1",
                    max_body_queue_size);
            }
        }
        # Capture host authority only when the controller itself is created by trusted (non-sandboxed) code,
        # so registering/cancelling the server-owned body Queue and resuming connection ops from sandboxed handlers
        # run with the server's own authority rather than tainting the connection with the handler's sandbox
        # (qore#9767).  None of these closures captures self (no cycle).
        if (!SandboxManager::isSandboxed()) {
            try {
                server_register_body_queue_call = call_static_method("SandboxManager", "createSystemPolicyCall",
                    sub (Http2PollOperation op, int sid, Queue q) {
                        op.registerStreamQueue(sid, q, NOTHING, True);
                    });
                server_cancel_body_queue_call = call_static_method("SandboxManager", "createSystemPolicyCall",
                    sub (Queue q, string err, string desc) {
                        q.setError(err, desc);
                    });
                server_resume_multiplexed_call = call_static_method("SandboxManager", "createSystemPolicyCall",
                    sub (HttpAsyncSocketIoController ctrl, AbstractPollOperation op, string uh, string state) {
                        ctrl.enqueueServerResume(op, uh, state);
                    });
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                    rethrow;
                }
            }
        }

        # last, as no destructor removes the entries if the constructor raises an exception
        # a target that is destroyed replaces itself in the entries of this controller (qore#8116); the registration
        # holds the controller by a weak reference, so that it does not keep the controller alive, and a call made
        # while the controller is destroyed raises an exception, which the registry ignores
        HttpAsyncSocketIoController weak_self := self;
        target_registry_key = Priv::HttpTargetRegistry::add(sub (HttpAsyncTarget target) {
            weak_self.replaceDestroyedTarget(target);
        });
        exit_stop_key = Priv::ControllerExitStops::add(self, sub () { weak_self.stop(); });
    }

    #! Registers a server-owned request body Queue on an HTTP/2 stream with the server's own authority when this
    #! controller was created by trusted host code and called from a sandboxed handler (qore#9767)
    private:internal registerServerBodyQueue(Http2PollOperation op, int sid, Queue q) {
        if (server_register_body_queue_call && SandboxManager::isSandboxed()) {
            server_register_body_queue_call(op, sid, q);
            return;
        }
        op.registerStreamQueue(sid, q, NOTHING, True);
    }

    #! Ends a server-owned request body Queue with an error using the server's own authority when this controller
    #! was created by trusted host code and called from a sandboxed handler (qore#9767)
    private:internal cancelServerBodyQueue(Queue q, string err, string desc) {
        if (server_cancel_body_queue_call && SandboxManager::isSandboxed()) {
            server_cancel_body_queue_call(q, err, desc);
            return;
        }
        q.setError(err, desc);
    }

    #! Resumes multiplexed reading with the server's own authority when this controller was created by trusted
    #! host code and called from a sandboxed handler (qore#9767)
    private:internal resumeMultiplexedReadingWithServerAuthority(AbstractPollOperation op, string uh, string state,
            *reference<bool> submitted) {
        if (server_resume_multiplexed_call && SandboxManager::isSandboxed()) {
            server_resume_multiplexed_call(self, op, uh, state);
            submitted = True;
            return;
        }
        resumeMultiplexedReading(op, uh, state, \submitted);
    }

    #! Enqueues a multiplexed resume to run on the host callback dispatcher (zero sandbox context; qore#9767)
    private:internal enqueueServerResume(AbstractPollOperation op, string uh, string state) {
        *EventNotifier n;
        {
            AutoLock al(resume_notifier_lock);
            n = resume_notifier;
            if (!n) {
                logIntern(stopping ? LoggerLevel::DEBUG : LoggerLevel::ERROR,
                    "cannot enqueue server resume for %y (%s): server resume notifier is not armed%s",
                    uh, state, stopping ? " (controller stopping)" : "");
                throw "HTTP-SERVER-RESUME-ERROR", sprintf("cannot resume %s stream %y: server resume notifier is "
                    "not armed", state, uh);
            }
            pending_server_resumes.push({
                "op": op,
                "uh": uh,
                "state": state,
            });
        }
        try {
            n.notify();
        } catch () {
        }
    }

    #! Lazily submits the host-owned resume notifier on the host dispatch thread so sandboxed callers can trigger
    #! resumeMultiplexedReading() without capturing their governing sandbox into AsyncIoController::submit() (qore#9767)
    /** If arming fails, the error is logged at ERROR level and the dispatched request still proceeds; a trusted
        handler resumes directly, while a sandboxed handler calling @ref enqueueServerResume() fails immediately with
        \c HTTP-SERVER-RESUME-ERROR instead of enqueuing an undrained resume.
    */
    private:internal ensureServerResumeNotifier() {
        if (!server_resume_multiplexed_call || SandboxManager::isSandboxed()) {
            return;
        }
        *EventNotifier notify_pending;
        {
            AutoLock al(resume_notifier_lock);
            if (resume_notifier || stopping) {
                return;
            }
            EventNotifier n();
            string owner = "http-server-resume:" + get_object_unique_hash(self);
            try {
                armServerResumeNotifierLocked(n, owner);
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "failed to arm server resume notifier: %s",
                    log_get_masked_exception_summary(ex));
                return;
            }
            resume_notifier = n;
            resume_notifier_owner = owner;
            if (pending_server_resumes.size() > 0) {
                notify_pending = n;
            }
        }
        if (notify_pending) {
            try {
                notify_pending.notify();
            } catch () {
            }
        }
    }

    #! Submits the one-shot notifier poll op; caller must hold @ref resume_notifier_lock on a host thread
    private:internal armServerResumeNotifierLocked(EventNotifier n, string owner) {
        HttpAsyncSocketIoController weak_self := self;
        controller.submit(<SocketPollOperationInfo>{
            "sock": n,
            "spop": new Priv::HttpServerResumeNotifierOp(n,
                sub () {
                    weak_self.drainServerResumes();
                },
                sub (hash<SocketPollResultInfo> result) {
                    weak_self.onServerResumeNotifierEnded(n, result);
                }),
            "owner": owner,
            "to": -1,
        });
    }

    #! Drains and resumes all currently queued host-authority multiplexed resumes on the calling host thread (qore#9767)
    private:internal drainPendingServerResumes() {
        while (True) {
            *hash<QueueTryResult<auto>> qr;
            try {
                qr = pending_server_resumes.tryGet();
            } catch () {
                break;
            }
            if (!qr) {
                break;
            }
            hash<auto> item = qr.value;
            try {
                resumeMultiplexedReading(item.op, item.uh, item.state);
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::DEBUG, "deferred server resume failed for %y: %s",
                    item.uh, log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Clears and optionally re-arms the server resume notifier if its poll op ends with cancellation or error (qore#9767)
    private:internal onServerResumeNotifierEnded(EventNotifier n, hash<SocketPollResultInfo> result) {
        bool need_renotify = False;
        bool drain_leftovers = False;
        *EventNotifier rearmed;
        {
            AutoLock al(resume_notifier_lock);
            if (resume_notifier !== n) {
                return;
            }
            remove resume_notifier;
            remove resume_notifier_owner;
            if (stopping) {
                return;
            }
            if (result.ex) {
                logIntern(LoggerLevel::ERROR, "server resume notifier operation failed: %s",
                    log_get_masked_exception_summary(result.ex));
            } else if (result.canceled) {
                if (controller.running()) {
                    logIntern(LoggerLevel::ERROR, "server resume notifier operation was canceled unexpectedly");
                } else {
                    logIntern(LoggerLevel::DEBUG,
                        "server resume notifier operation canceled during I/O controller shutdown");
                }
            }
            if (pending_server_resumes.size() > 0) {
                EventNotifier next_n();
                string next_owner = "http-server-resume:" + get_object_unique_hash(self);
                try {
                    armServerResumeNotifierLocked(next_n, next_owner);
                    resume_notifier = next_n;
                    resume_notifier_owner = next_owner;
                    rearmed = next_n;
                    need_renotify = True;
                } catch (hash<ExceptionInfo> ex) {
                    logIntern(LoggerLevel::ERROR, "failed to re-arm server resume notifier after failure: %s",
                        log_get_masked_exception_summary(ex));
                    # We are on a host thread and resume_notifier is cleared, so resume any queued entries now
                    # instead of leaving them stranded until a later streamed request re-arms the notifier
                    drain_leftovers = True;
                }
            }
        }
        if (need_renotify && rearmed) {
            try {
                rearmed.notify();
            } catch () {
            }
        } else if (drain_leftovers) {
            drainPendingServerResumes();
        }
    }

    #! Runs on the host callback dispatcher thread when @ref resume_notifier fires (qore#9767)
    private:internal drainServerResumes() {
        *EventNotifier n;
        {
            AutoLock al(resume_notifier_lock);
            n = resume_notifier;
        }
        if (!n) {
            return;
        }
        try {
            n.acknowledge();
        } catch () {
        }
        drainPendingServerResumes();
%ifdef QoreDebug
        HttpAsyncSocketIoController::callServerResumeDrainHook(self);
%endif
        bool need_renotify = False;
        bool drain_leftovers = False;
        {
            AutoLock al(resume_notifier_lock);
            if (!stopping && resume_notifier) {
                try {
                    armServerResumeNotifierLocked(resume_notifier, resume_notifier_owner);
                    if (pending_server_resumes.size() > 0) {
                        need_renotify = True;
                    }
                } catch (hash<ExceptionInfo> ex) {
                    remove resume_notifier;
                    remove resume_notifier_owner;
                    logIntern(LoggerLevel::ERROR, "failed to re-arm server resume notifier: %s",
                        log_get_masked_exception_summary(ex));
                    # Resume any entries pushed between the drain above and clearing resume_notifier directly on this
                    # host thread so they are not stranded until a later request re-arms the notifier
                    if (pending_server_resumes.size() > 0) {
                        drain_leftovers = True;
                    }
                }
            }
        }
        if (need_renotify) {
            try {
                n.notify();
            } catch () {
            }
        } else if (drain_leftovers) {
            drainPendingServerResumes();
        }
    }

    #! Cancels and clears the lazy host resume notifier on shutdown (qore#9767)
    private:internal stopServerResumeNotifier() {
        *string owner;
        {
            AutoLock al(resume_notifier_lock);
            owner = remove resume_notifier_owner;
            remove resume_notifier;
        }
        if (owner) {
            try {
                controller.cancelByOwner(owner);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "cancelling server resume notifier", ex);
            }
        }
        try {
            pending_server_resumes.clear();
        } catch () {
        }
    }

    #! Sets how the query values of the request targets that the diagnostics log are masked
    /** @param mask the masking (see @ref httpserverutil_query_log_masking)

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change
        the masking of an object that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")

        @since HttpServerAsyncIo 1.0
    */
    setRequestQueryLogMasking(HttpQueryLogMask mask) {
        # the masking protects the credentials of the requests of the controller's owner
        SandboxManager::checkObjectOwnedByCaller(self, "change the masking of the logged request targets of");
        query_log_mask = mask;
    }

    #! Updates the logger used for HTTP-level async I/O diagnostics
    /** Call this when the application reconfigures its logging (e.g. after reading
        logger parameters from a database) so that ERROR messages from the HTTP/2
        handler pool are not silently dropped.

        @param new_logger the new logger to use (NOTHING disables logging)

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change
        the logger of an object that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")

        @since Qore 3.0.0
    */
    setLogger(*LoggerInterface new_logger) {
        # the state can be shared with other owners (issue 7035)
        SandboxManager::checkObjectOwnedByCaller(self, "change the logger of");
        logger = new_logger;
    }

    #! Sets a callback that gets the messages of the controller instead of its logger
    /** With a callback, the controller gives each request that arrives an @ref HttpRequestLogContext object in the
        \c "log-context" key of the request context.  The application can set a value there, once, and the callback gets
        this value with each message about the request, also with the messages that are written after the handler has
        returned (about a response that is still being sent, the end of an SSE stream or of a WebSocket connection).

        @par Example:
        @code{.py}
controller.setLogCallback(sub (int level, string msg, auto value) {
    app_log(level, msg, value.request_id);
}, LoggerLevel::INFO);

# in the handler, after the request has been authenticated; a request that arrived before the callback was set
# has no object
if (cx."log-context") {
    cx."log-context".setValue({"request_id": id});
}
        @endcode

        - The callback gets the level (see @ref Qore::Logger::LoggerLevel "LoggerLevel"), the finished message, with the
          sensitive data masked as for the logger, and the value: @ref nothing if the message is not about one request
          (a listener, the start and stop, an idle connection, an HTTP/2 or HTTP/3 connection with all its streams) or
          if no value has been set yet.
        - It is called in the thread that writes the message: a thread of a handler or of a callback, or one that stops
          the controller, and by several threads at the same time.  It must not block, must not call the server and must
          not wait for a thread that does: some messages, such as those about listeners and closed persistent sessions,
          are written while the controller holds one of its locks.
        - In a thread that runs for sandboxed code, such as a handler of a sandboxed Program that registers a
          connection, the callback acts for that code: a check such as
          @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()" refuses a
          change to an object of the application, and the message is lost, as the exception is ignored.
        - An exception that it raises is ignored, as one of the logger is.
        - It gets only the messages of the controller, not those of the HTTP server and its listeners.  A subclass of
          this class with a \c log() method of its own gets the messages itself, without a value; the callback is then
          only called if this method calls that of this class.

        @param cb the callback, or @ref nothing to remove it; the logger then gets the messages again
        @param level the messages of this level and above are given to the callback; if not given, the logger decides
        which messages are written, and without a logger all are

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change
        the callback of an object that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")

        @since HttpServerAsyncIo 1.28
    */
    setLogCallback(*code<nothing(int, string, auto)> cb, *int level) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the log callback of");
        # one value, so that a message never gets the callback with another one's level
        log_callback = cb ? {"cb": cb, "level": level} : NOTHING;
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that startDrain() calls after its snapshot of the connections (debug builds of the library only)
    /** For tests: the hook runs after the drain has taken its snapshot of the connections and before it stops
        accepting, so that a test can have a connection accepted in between (qore#7438).  It is process-wide (it is
        called by every controller in the process), so only trusted code with process control can set it, and the
        method exists only in a debug build of the library

        @param hook the hook, called with the controller in the thread of the drain, or @ref nothing to remove it; an
        exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetDrainSnapshotHook(*code<nothing(HttpAsyncSocketIoController)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the drain snapshot hook of HTTP servers", hook);
        # the functional domain of these methods refuses a caller restricted from process control; restricted Programs
        # load this module, so they do not call Program::getCallerCapabilityMask(), which is of that domain itself
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the drain snapshot hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_drain_snapshot_hook = hook;
    }

    #! Sets the test hook that is told about the requests that wait for a handler thread (debug builds only)
    /** For tests: the hook is called for the requests of HTTP/2 and HTTP/3 connections:
        - \c "arrive": a request above the limit has arrived
        - \c "wait": a request starts to wait
        - \c "prepared": a request that waits has been prepared, which can have given it to a persistent session; told
          again each time a persistent session of the connection starts
        - \c "ready": the request still waits after that
        - \c "start": the task of a request that has waited has been submitted; the task can have begun already
        - \c "run": the thread of a request is about to look whether the client has ended the stream
        - \c "release": a request has given its place back, as its handler has returned and the body of its answer needs
          no thread any more, or as it gets none
        - \c "leave": a request has left the queue, as its client has ended the stream or as a persistent session has
          taken it
        - \c "gone": the client has ended the stream of a request that is being prepared; \c "leave" follows
        - \c "refuse": a request that has waited is refused
        - \c "session": a persistent session of the connection starts
        - \c "swept": the requests that wait have been refused for a listener or a connection; one that is being
          prepared is refused by the thread that prepares it, after that
        - \c "close": the same for a stop of the controller

        The hook is process-wide (it is called for the connections of every server in the process), so only trusted code
        with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the event, the key of the connection, and the numbers of its requests with a
        thread and of those that wait, or @ref nothing to remove it; an exception that it raises is ignored.  For
        \c "swept" and \c "close", the key is the start of the keys of the connections, or empty for all, and the
        numbers are not meaningful

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetRequestPlaceHook(*code<nothing(string, string, int, int)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the request place hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the request place hook of HTTP servers from a context with "
                "restricted process control";
        }
        Priv::HttpConnectionPlaces::hook = hook;
    }

    #! Sets the test hook that the completion of a lingering close calls (debug builds of the library only)
    /** For tests: the hook is process-wide (it is called for the connections of every server in the process), so
        only trusted code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller and the unique hash of the connection in the thread of the
        completion, when the connection has been removed, or @ref nothing to remove it; an exception that it raises
        is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetLingeringCloseHook(*code<nothing(HttpAsyncSocketIoController, string)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the lingering close hook of HTTP connections", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the lingering close hook of HTTP connections from a context with "
                "restricted process control";
        }
        dbg_lingering_close_hook = hook;
    }

    #! Sets the test hook that the destructor of a controller calls first (debug builds of the library only)
    /** For tests: the hook is process-wide (it is called by the destructor of every controller in the process), so
        only trusted code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller in the thread of the destructor, or @ref nothing to remove
        it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetDestructorHook(*code<nothing(HttpAsyncSocketIoController)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the destructor hook of HTTP I/O controllers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the destructor hook of HTTP I/O controllers from a context with "
                "restricted process control";
        }
        dbg_destructor_hook = hook;
    }

    #! Sets the test hook that the completion of an accept calls before the connection is registered (debug builds of
    #! the library only)
    /** For tests: the hook runs after the completion has checked that the listener accepts connections, so that a test
        can have the stop of the listener run before the connection is registered (qore#7692).  It is process-wide
        (it is called by every controller in the process), so only trusted code with process control can set it, and
        the method exists only in a debug build of the library

        @param hook the hook, called with the controller and the unique hash of the connection in the thread of the
        completion, or @ref nothing to remove it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetAcceptHook(*code<nothing(HttpAsyncSocketIoController, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the accept hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the accept hook of HTTP servers from a context with restricted "
                "process control";
        }
        dbg_accept_hook = hook;
    }

    #! Sets the test hook that an HTTP/1.1 request handled on the handler pool calls after its result was handled
    #! (debug builds of the library only)
    /** For tests: the hook runs in the request's handler-pool task after the request's result was handled and before
        the request's dispatch ends (a request dispatched on its header; qore#7784).  It is process-wide (it is called
        by every controller in the process), so only trusted code with process control can set it, and the method
        exists only in a debug build of the library

        @param hook the hook, called with the controller and the unique hash of the connection, or @ref nothing to
        remove it; an exception that it raises is ignored; it is not called when the controller was deleted

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetDispatchResultHook(*code<nothing(HttpAsyncSocketIoController, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the dispatch result hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the dispatch result hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_dispatch_result_hook = hook;
    }

    #! Sets the test hook that the end of an HTTP/1.1 dispatch on one of its error paths calls (debug builds of the
    #! library only)
    /** For tests: the hook runs in the thread of the dispatch before its count ends, after the request's error was
        handled (the connection closed, the target's onError() or cancelPreparedHttpRequest() called), so that a test
        can delete the controller at that point (qore#7784).  It is process-wide (it is called by every controller in
        the process), so only trusted code with process control can set it, and the method exists only in a debug
        build of the library

        @param hook the hook, called with the controller and the unique hash of the connection, or @ref nothing to
        remove it; an exception that it raises is ignored; it is not called when the controller was deleted

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetRunningDispatchEndHook(*code<nothing(HttpAsyncSocketIoController, string)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the dispatch end hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the dispatch end hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_running_dispatch_end_hook = hook;
    }

    #! Sets the test hook that drainServerResumes() calls after draining queued resumes and before acquiring
    #! resume_notifier_lock to re-arm the notifier (debug builds of the library only)
    /** For tests: the hook runs on the host callback dispatcher thread in the window between
        drainPendingServerResumes() returning and acquiring resume_notifier_lock to re-arm the notifier, so that a
        test can deterministically enqueue another server resume before a failing re-arm (qore#9767).  It is
        process-wide (it is called by every controller in the process), so only trusted code with process control can
        set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller, or @ref nothing to remove it; an exception that it raises is
        ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetServerResumeDrainHook(*code<nothing(HttpAsyncSocketIoController)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the server resume drain hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the server resume drain hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_server_resume_drain_hook = hook;
    }

    #! Sets the test hook that the runner of a task of submitToHandlerPool() calls when its run raised an exception
    #! (debug builds of the library only)
    /** For tests: the hook runs in the worker of the task, after the task's run has ended and before the pool's task
        error callback ends the work item that the run left (see Priv::HttpHandlerPool::taskError()), so that a test
        can check that the task still counts as active there (qore#8600).  It is process-wide (it is called by every
        controller in the process), so only trusted code with process control can set it, and the method exists only
        in a debug build of the library

        @param hook the hook, called with the error of the task's exception, or @ref nothing to remove it; an exception
        that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed code or acts for it
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetHandlerTaskErrorHook(*code<nothing(string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("set the handler task error hook of HTTP servers");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the handler task error hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_handler_task_error_hook = hook;
    }

    #! Sets the test hook that a completion of an HTTP/3 listener's operation calls where it can find the listener's
    #! target deleted (debug builds of the library only)
    /** For tests: the hook runs in the thread of the completion, at the start of an accept-level completion of the
        listener's operation (\c "accept", before the operation is submitted again or the listener's first request is
        handled) and after a request has tested whether the listener's target was deleted (\c "request"), so that a
        test can have another thread delete the target there (qore#8067).  It is process-wide (it is called by every
        controller in the process), so only trusted code with process control can set it, and the method exists only
        in a debug build of the library

        @param hook the hook, called with the controller, where it is called (\c "accept" or \c "request") and the
        hash that the listener is registered with, or @ref nothing to remove it; an exception that it raises is
        ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetH3TargetHook(*code<nothing(HttpAsyncSocketIoController, string, string)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the HTTP/3 target hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the HTTP/3 target hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_h3_target_hook = hook;
    }

    #! Sets the test hook that an HTTP/1.1 completion calls before it updates the entry of its connection (debug builds
    #! of the library only)
    /** For tests: the hook runs in the thread of the completion, after the completion has read the connection's entry
        and before it takes the lock to update or remove it: when the headers of a streaming response (SSE) were sent,
        before the stream starts (\c "stream-start"), and when the read-header operation of a connection (in the
        ReadHeader state, as a connection's first request is read when the listener has no fast routes) has read a
        request's header, before the request is handled, which registers the read of a body that is read before the
        dispatch, or removes the entry for the dispatch (\c "header-read"), so that a test can have another thread
        remove the entry there, as the close of a listener's connections or a stop of the controller does
        (qore#8044); and when a response that an operation of its own sent is complete, before the connection is kept
        or closed (\c "response-sent"), so that a test can start a drain there; and before a response waits for its
        delay (\c "response-delayed"), so that a test can delete the async target there; and, before the entry is read,
        when the operation that sent a response is complete (\c "response-written"), so that a test can have another
        thread close the connection there.  It is process-wide (it is called by every controller in the process), so
        only trusted code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller, where it is called (\c "stream-start", \c "header-read",
        \c "response-sent", \c "response-delayed" or \c "response-written") and the unique hash of the connection, or
        @ref nothing to remove it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetConnectionUpdateHook(*code<nothing(HttpAsyncSocketIoController, string, string)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the connection update hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the connection update hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_conn_update_hook = hook;
    }

    #! Sets the test hook that the stop of the accepts of a listener whose async target or listening socket was deleted
    #! calls before it claims the listener (debug builds of the library only)
    /** For tests: the hook runs in the thread of the stop (stopAcceptingOfDeleted()), after the result that asks for it
        was decided for a registration of the listener and before the stop claims the listener, so that a test can have
        the listener removed and added again there (qore#8199).  It is process-wide (it is called by every controller in
        the process), so only trusted code with process control can set it, and the method exists only in a debug build
        of the library

        @param hook the hook, called with the controller, the hash that the listener is registered with and the
        registration that the stop is for (\c 0 for any), or @ref nothing to remove it; an exception that it raises is
        ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetDeletedStopHook(*code<nothing(HttpAsyncSocketIoController, string, int)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the deleted-object stop hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the deleted-object stop hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_deleted_stop_hook = hook;
    }

    #! Sets the test hook that a stop of a controller calls at its phases (debug builds of the library only)
    /** For tests (qore#8109): the hook runs in the thread of the stop, with no lock held (except at
        \c "join-woken"), at these phases:
        - \c "last-flush": the stop of the running controller is about to make its last flush of the callbacks of the
          async I/O controller (qore#8182)
        - \c "ended": the stop of the running controller has made its last flush of the callbacks of the async I/O
          controller, before it ends
        - \c "join-wait": a stop that joins the stop that runs starts to wait for it to end
        - \c "join-woken": the wait of that stop has ended, with the controller's lock held for writing; the
          controller can be deleted once the lock is released by the stop that ran (qore#8166)
        - \c "pool-thread": a stop of the running controller that does not run in a task of its handler pool is about
          to start the thread that stops the pool
        - \c "pool-thread-tried": that thread was started, or could not be
        - \c "pool-stop-direct": no thread could be started, and the stop stops the pool in its own thread
        - \c "submissions-made": a stop that waited for the submissions of connection operations that passed their
          stopping check (see dbgSetStopSubmitWaitHook()) has seen them made, before it cancels the operations (not
          called when the wait failed with an error, which is logged); the threads of the submissions go on, and a
          test can hold the stop (and the destructor that runs it) until they have reached a point that it checks
          (qore#8510)

        It is process-wide (it is called by every controller in the process), so only trusted code with process
        control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller and the phase, or @ref nothing to remove it; an exception
        that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetStopPhaseHook(*code<nothing(HttpAsyncSocketIoController, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the stop phase hook of HTTP I/O controllers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the stop phase hook of HTTP I/O controllers from a context with "
                "restricted process control";
        }
        dbg_stop_phase_hook = hook;
    }

    #! Sets the test hook called right after getPoolStopWait() signals done (debug builds of the library only)
    /** For tests (qore#10250): allows holding the background pool-stop thread right after it wakes waitPoolStop()
        to verify it no longer holds the pool or logger references.  Process-wide; only trusted code with process
        control can set it.
    */
    static dbgSetPoolStopDoneHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the pool stop done hook of HTTP I/O controllers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the pool stop done hook of HTTP I/O controllers from a context "
                "with restricted process control";
        }
        dbg_pool_stop_done_hook = hook;
    }

    #! Sets the test hook called in the background thread spawned by startStreamsClosed() (debug builds only)
    /** For tests (qore#10250): allows observing or holding the background stream-close notification thread.
        Process-wide; only trusted code with process control can set it.
    */
    static dbgSetStreamsClosedHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the streams closed hook of HTTP I/O controllers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the streams closed hook of HTTP I/O controllers from a context "
                "with restricted process control";
        }
        dbg_streams_closed_hook = hook;
    }

    #! Makes the stops of controllers fail to start the thread that stops the handler pool (debug builds of the library
    #! only)
    /** For tests (qore#8109): the start fails as when no thread can be started (a thread limit).  It is process-wide
        (it applies to the stops of every controller in the process), so only trusted code with process control can
        set it, and the method exists only in a debug build of the library

        @param fail @ref True to make the starts fail, @ref False to start the thread again

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetFailPoolStopThread(bool fail) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("make the stops of HTTP I/O controllers fail to start a thread");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot make the stops of HTTP I/O controllers fail to start a thread from a "
                "context with restricted process control";
        }
        dbg_fail_pool_stop_thread = fail;
    }

    #! Sets the test hook that the submission of a connection operation calls after its stopping check, before the
    #! operation is submitted (debug builds of the library only)
    /** For tests: the hook runs in the submitting thread, so that a test can have a stop run while a submission that
        passed its check is pending (qore#8097).  It is process-wide (it is called by every controller in the
        process), so only trusted code with process control can set it, and the method exists only in a debug build of
        the library

        @param hook the hook, called with the controller and the unique hash of the connection, or @ref nothing to
        remove it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetConnectionSubmitHook(*code<nothing(HttpAsyncSocketIoController, string)> hook)
            [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the connection submission hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the connection submission hook of HTTP servers from a context "
                "with restricted process control";
        }
        dbg_connection_submit_hook = hook;
    }

    #! Sets the test hook that a stop calls when it waits for the pending submissions of connection operations
    #! (debug builds of the library only)
    /** For tests: the hook runs in the stopping thread after the stop set its flag, before it waits for the
        submissions that passed their stopping check (qore#8097); it is not called when there is none.  It is
        process-wide (it is called by every controller in the process), so only trusted code with process control can
        set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the controller, or @ref nothing to remove it; an exception that it raises is
        ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetStopSubmitWaitHook(*code<nothing(HttpAsyncSocketIoController)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the stop submission wait hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the stop submission wait hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_stop_submit_wait_hook = hook;
    }

    #! Sets the test hook that a submission of a connection operation calls when it is refused after its count was
    #! released (debug builds of the library only)
    /** For tests: the hook runs in the submitting thread when the submission, whose count a stop in code that it
        called released, finds its controller stopped, started again after a stop, or deleted, and refuses the
        operation (qore#8097).  It is process-wide (it is called by every controller in the process), so only trusted
        code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the unique hash of the connection and @ref True if the controller was
        deleted, or @ref nothing to remove it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it, or the hook records sandbox
        provenance, runs code of a sandboxed Program, or cannot be checked (governed trusted code creates hooks in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetSubmissionRefusedHook(*code<nothing(string, bool)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the submission refusal hook of HTTP servers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the submission refusal hook of HTTP servers from a context with "
                "restricted process control";
        }
        dbg_submission_refused_hook = hook;
    }
    #! @endcond
%endif

    #! Calls the test hook of the phases of a stop (see dbgSetStopPhaseHook()); an exception that it raises is ignored
    private:internal callStopPhaseHook(string phase) {
        *code<nothing(HttpAsyncSocketIoController, string)> hook = dbg_stop_phase_hook;
        if (hook) {
            try {
                hook(self, phase);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }

    #! @cond nodoc
    #! Calls code that stops an HTTP server with the counts of the calling thread's submissions of connection
    #! operations released while it runs (qore#8097)
    /** For HttpServer: the stop of a server flushes the callbacks of the async I/O controller and waits for its
        listeners before it stops its controller; in code that a submission of a connection operation calls (of any
        controller), the thread's submissions are released while the stop runs, as for a stop of a controller made
        there (see stop()), so that a stop of a controller that waits for those submissions, for example in a callback
        that the server's flush waits for, does not wait for this thread while this thread waits for it.  Outside a
        submission, the code is just called

        @param stop the code that runs the stop
    */
    static callWithThreadSubmissionsReleased(code<nothing()> stop) {
        *hash<HttpReleasedSubmissionsInfo> held = releaseThreadSubmissions();
        on_exit if (held) {
            restoreThreadSubmissions(held);
        }
        stop();
    }

    #! Returns @ref True if a stop of an HTTP server can wait for what the calling thread runs
    /** For HttpServer, for a thread that can no longer tell the server what it runs, as the server was deleted: a
        callback of the async I/O controller, a task of a handler pool or a dispatch, of any controller
    */
    static bool canStopWaitForThread() {
        if (running_handler_pool || handler_task_count || running_dispatch) {
            return True;
        }
        try {
            return AsyncIoController::inCallback();
        } catch (hash<ExceptionInfo> ex) {
            # not known
            return True;
        }
    }
    #! @endcond

    #! Raises an exception: a controller cannot be copied
    /** A copy would have the original's registrations and operations

        @throw COPY-ERROR always

        @since HttpServerAsyncIo 1.27
    */
    copy() {
        throw "COPY-ERROR", "this object cannot be copied";
    }

    #! Destructor stops the controller
    /** A stop of the controller in progress in another thread is waited for, also in a callback of the async I/O
        controller, where the flushes of the stop in progress do not wait for the callback meanwhile (see stop())
    */
    destructor() {
        # test hook (a debug build of the library only, qore#6967)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_destructor_hook) {
            try {
                dbg_destructor_hook(self);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        if (target_registry_key) {
            Priv::HttpTargetRegistry::del(target_registry_key);
        }
        if (exit_stop_key) {
            Priv::ControllerExitStops::del(exit_stop_key);
        }
        # the stop that the destructor runs never returns before a stop in progress has ended (see joinStop())
        destructor_tid = gettid();
        stop();
    }

    #! Returns information about the requests that wait for a handler thread, if their number has a limit
    /** @return the number of requests and their limit, or @ref nothing if their number has no limit (see the
        \c max_waiting_requests option of the constructor)

        @since HttpServerAsyncIo 1.22
    */
    *hash<HttpWaitingRequestInfo> getWaitingRequestInfo() {
        return waiting_requests ? waiting_requests.getInfo() : NOTHING;
    }

    #! Returns the answer of a request for which there is no place among those that wait for a handler thread
    /** The request is not authenticated, and its target does not get it

        @param conn_info the request
        @param ttl the idle time of an HTTP/1.x connection, which is kept if the body of the request was read
    */
    private:internal hash<HttpRequestResultInfo> refuseWaitingRequest(hash<HttpConnectionInfo> conn_info,
            *timeout ttl) {
        if (int refused = waiting_requests.getRefusedToLog()) {
            logIntern(LoggerLevel::WARN, "requests refused with 503 as too many wait for a handler thread: %d "
                "(max_waiting_requests: %d)", refused, waiting_requests.getInfo().max_waiting);
        }
        bool head = conn_info.hdr.method == "HEAD";
        # the rest of a body that was not read cannot be told apart from the next request
        bool close = !exists ttl || conn_info.header_info.close
            || HttpAsyncSocketIoController::bodyIsUnread(conn_info);
        hash<auto> hdr = {"Content-Type": "text/plain", "Retry-After": "1"};
        if (exists ttl) {
            hdr.Connection = close ? "close" : "Keep-Alive";
        }
        return <HttpRequestResultInfo>{
            "head": head,
            "code": 503,
            "status_message": "Service Unavailable",
            "hdr": hdr,
            "body": head ? NOTHING : "Service Unavailable",
            "close": close,
            "return_to_idle": !close,
            "ttl": ttl,
        };
    }

    #! Returns @ref True "True" if the body of an HTTP/1.x request, or the rest of it, has not been read
    private:internal static bool bodyIsUnread(hash<HttpConnectionInfo> conn_info) {
        return !exists conn_info.header_info.body && (exists http_get_field(conn_info.hdr, "transfer-encoding")
            || (http_get_field(conn_info.hdr, "content-length") ?? "0") != "0");
    }

    #! Returns the target's answer to an HTTP/1.x request that no handler thread gets
    /** If the body of the request was not read, the connection is closed after the answer: the rest of the body would
        be taken for the next request

        @param conn_info the request
        @param result the result of @ref HttpAsyncTarget::tryInlineRequest() or
        @ref HttpAsyncTarget::prepareHttpRequest()
    */
    private:internal static hash<HttpRequestResultInfo> getEarlyResult(hash<HttpConnectionInfo> conn_info,
            hash<HttpRequestResultInfo> result) {
        if (result.return_to_idle && !conn_info.header_info.http2 && !conn_info.header_info.http3
                && HttpAsyncSocketIoController::bodyIsUnread(conn_info)) {
            result.close = True;
            result.return_to_idle = False;
            if (result.code) {
                map remove result.hdr{$1}, keys result.hdr, $1.lwr() == "connection";
                result.hdr.Connection = "close";
            }
        }
        return result;
    }

    #! Returns the bytes that are reserved for HTTP/1.x request bodies that are read without a handler thread
    /** A body with a \c Content-Length is counted with its whole size, from its first part until a handler thread has
        its request, unless it is complete with its first part.  All of them together have 64 MiB; while there is no
        room for another body, a handler thread reads it, after the authentication.

        @param max_wait the longest time to wait until there is none, for a program that waits for the end of its
        requests

        @return the number of bytes, 0 if there is no such body

        @since HttpServerAsyncIo 1.22
    */
    int getPendingBodySize(timeout max_wait = 0) {
        return pending_bodies.wait(max_wait);
    }

    #! Starts the I/O controller
    start() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        {
            AutoWriteLock al(m_pin);
            # a restarted controller counts its drains from zero: a stop leaves no dispatch or connection of the
            # previous run, but a handler task that the stop canceled before it ran never ended its dispatch
            if (has_been_stopped) {
                drain_conns = new Counter();
                dispatch_count = new Counter();
                # the entries that the stop removed are gone, and its completions have run (see stopIntern()): the
                # removal checks are needed again only for the listeners removed before (qore#8128)
                have_removed_listeners = boolean(removed_listeners);
            }
            has_been_stopped = False;
            # a stop that waits for a stop in progress stops the controller again (see joinStop(), qore#8109)
            ++start_gen;
            # Recreate handler pool if it was stopped (stop() doesn't recreate to avoid
            # leaving worker threads running that would block process exit)
            if (pool_stopped) {
                handler_pool = new Priv::HttpHandlerPool(pool_opts);
                pool_stopped = False;
                # a stop of the stopped controller kept the flag set (see stop(), qore#8088); not cleared while a
                # stop runs in another thread, which sets pool_stopped last
                stopping = False;
                places.open();
            } else if (!stop_running) {
                # the pool of the previous run is kept, as it could not be stopped
                places.open();
            }
        }
        if (!controller.running()) {
            controller.start();
        }
        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO, "HttpAsyncSocketIoController started (%d I/O threads)",
                    1);
            }
        }
    }

    #! Stops the HTTP controller
    /** Cancels all HTTP operations by their owners.
        Does NOT stop the shared controller — other users may still be using it.
        If the controller was created internally, it is stopped.
    */
    #! Pushes a \c close sentinel to every registered persistent-mux queue
    /** Called from both @ref stop() and \c HttpServer::stopNoWait()() so that
        dedicated persistent-handler threads blocked in @ref Qore::Thread::Queue::get() on the
        queue's idle TTL (default 75 s) exit promptly on shutdown.

        Without this, a \c stopNoWait() shutdown path (the one Qorus uses) would
        wait up to the full TTL for each dedicated handler before
        \c HttpListener::stop()'s connection-thread WaitGroup drains — making
        server shutdown visibly sluggish even though all I/O is async.

        Safe to call multiple times.
    */
    signalPersistentQueuesToClose() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        foreach string key in (keys persistent_queues) {
            persistent_queues{key}.queue.push({"type": "close"});
        }
    }

    #! Logs the error of a step of a stop with logShutdownException() of the controller; raises no exception
    /** For the stop paths, which raise no exception: the controller can be deleted by another thread while a stop runs,
        and a method call on a deleted object raises (a deleted controller is no value for its class type: the error
        is not logged then)
    */
    private:internal static logShutdownExceptionOf(*HttpAsyncSocketIoController ctrl, string action,
            hash<ExceptionInfo> ex) {
        if (ctrl) {
            try {
                ctrl.logShutdownException(action, ex);
            } catch () {
            }
        }
    }

    private logShutdownException(string action, hash<ExceptionInfo> ex) {
        logIntern(LoggerLevel::ERROR, "Async HTTP shutdown %s failed: %s", action,
            log_get_masked_exception_summary(ex));
    }

    private dispatchOnError(*HttpAsyncTarget target, *Socket sock, hash<ExceptionInfo> ex,
            *HttpServer::HttpListenerInterface listener, *hash<auto> cx, *string uh, string phase) {
        string id = uh ?? "<unknown>";
        if (!exists target || !exists sock) {
            logRequest(cx."log-context", LoggerLevel::DEBUG,
                "Skipping onError callback for %s during %s: target=%y socket=%y (%s)", id, phase, exists target,
                exists sock, log_get_masked_exception_summary(ex));
            return;
        }
        try {
            call_object_method(target, "onError", sock, ex, listener, cx);
        } catch () {
            logRequest(cx."log-context", LoggerLevel::ERROR, "onError callback threw for %s during %s", id, phase);
        }
    }

    private bool wakeSocketIfPresent(*AbstractPollableIoObjectBase sock, *string uh, string phase,
            auto log_context) {
        string id = uh ?? "<unknown>";
        if (!exists sock) {
            logRequest(log_context, LoggerLevel::DEBUG, "Skipping socket wake for %s during %s: no socket", id, phase);
            return False;
        }
        try {
            controller.wakeSocket(sock);
            return True;
        } catch () {
            logRequest(log_context, LoggerLevel::DEBUG, "Socket wake failed for %s during %s", id, phase);
            return False;
        }
    }

    #! Starts draining the server's connections before a stop; returns at once
    /** No new connection is accepted and no new request is taken, and each connection is closed when it has answered
        the requests that it has:
        - HTTP/1.1: an idle keep-alive connection is closed at once; a request in progress is answered with
          \c Connection: \c close and the connection is closed after the response
        - HTTP/2: a \c GOAWAY frame tells the client the last stream that the server processed; the connection is
          closed when its open streams have ended

        The event streams end here, after the data that they have queued, as they have no end that the drain could
        wait for (<a href="https://github.com/qoretechnologies/qore/issues/9937">issue 9937</a>).  The other
        long-lived connections (WebSocket) are closed by the server after the drain starts, with their protocol's
        close; a CONNECT tunnel is ended.  Use waitDrain() to wait for the drain to end, and stop()
        afterwards to stop the controller, which closes whatever is left.

        Does nothing if a drain was started already or the controller is stopping.

        @since HttpServerAsyncIo 1.0
    */
    startDrain() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        list<string> accept_owners = ();
        list<*Socket> accept_socks = ();
        list<Socket> h3_socks = ();
        hash<auto> snap;
        list<AbstractSseConnection> sse_list = ();
        {
            AutoWriteLock al(m_pin);
            if (server_draining || stopping) {
                return;
            }
            server_draining = True;
            draining = True;
            foreach hash<auto> i in (listeners.pairIterator()) {
                # a listening socket that was deleted is no value (qore#7760), and needs no close (qore#8017)
                *Socket ls = i.value.listener;
                if (i.value.http_version != HttpVersionMode::H3) {
                    push accept_owners, i.key;
                    push accept_socks, ls;
                } else {
                    # the listener's operation drains its sessions and ends when none is left; that of a listener that
                    # stopped accepting (whose target was deleted, for example) ends when its sessions have ended,
                    # and may have ended already: it is not waited for then (see markH3OperationEnded(), qore#8016)
                    if (!listener_states{i.key}.h3_op_ended) {
                        h3_drain_tokens{i.key} = HttpDrainToken::make(drain_conns);
                    }
                    if (ls) {
                        push h3_socks, ls;
                    }
                }
            }
            snap = takeDrainSnapshotUnlocked(NOTHING, drain_conns);
            sse_list = getSseStreamsUnlocked();
        }
        # test hook (a debug build of the library only): between the snapshot of the connections and the cancel of the
        # accept operations (qore#7438)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_drain_snapshot_hook) {
            try {
                dbg_drain_snapshot_hook(self);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        logIntern(LoggerLevel::INFO, "Async HTTP drain started: %d connection(s) to drain, %d HTTP/2, %d idle, %d "
            "HTTP/3 listener(s)", drain_conns.getCount(), snap.h2ops.size(),
            snap.idle_socks.size() + snap.fused_socks.size(), h3_socks.size());
        # stop accepting: the accept operations of the TCP listeners are canceled, and none is submitted again; then
        # the listening sockets are closed, so that a client that connects now is refused at once instead of waiting
        # in the backlog for the end of the drain (the listener's own stop closes it again, which does nothing)
        foreach string owner in (accept_owners) {
            try {
                controller.cancelByOwner(owner);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("canceling the accept operations of listener " + owner, ex);
            }
        }
        # a listener that was deleted since the snapshot was taken is no value, and is closed
        foreach *Socket lsock in (accept_socks) {
            if (!lsock) {
                continue;
            }
            string lhash = accept_owners[$#];
            try {
                lsock.shutdown();
                lsock.close();
            } catch (hash<ExceptionInfo> ex) {
                # the listener can also be deleted by another thread during the calls: its deletion closes it
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    logShutdownException("closing listening socket " + lhash, ex);
                }
            }
        }
        startSnapshotDrain(snap);
        # HTTP/3: each session is sent a GOAWAY notice and is closed when its requests end; the operation is woken to
        # start at once
        foreach Socket sock in (h3_socks) {
            try {
                sock.drainHttpConnection();
                wakeSocketIfPresent(sock, get_object_unique_hash(sock), "drain");
            } catch (hash<ExceptionInfo> ex) {
                # a socket whose deletion is in progress refuses the calls, and has no session to drain (qore#8017)
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    logShutdownException("draining an HTTP/3 listener", ex);
                }
            }
        }
        endDrainingSseStreams(remove sse_list);
    }

    #! Counts the connections of a drain and marks them as draining; the write lock (m) must be held
    /** Each connection gets a drain token that counts it for the drain (or the drain's Counter is added to the token
        that it has from another drain); an HTTP/1.1 connection is marked so that its keep-alive operation ends after
        its response (one that waits for a request: also at once if none has arrived)

        @param lds the state of the listener whose connections are drained, or @ref nothing for every connection (the
        server's drain)
        @param c the Counter of the drain

        @return a hash with the connections that the caller drains outside the lock: \c h2ops (the operations of the
        HTTP/2 connections), \c idle_socks (the idle connections to close), \c fused_socks (the operations that wait
        for a request, to wake), \c sse_ops (the event streams of HTTP/1.x connections, to end), and \c keys (the keys
        of the connections)
    */
    private hash<auto> takeDrainSnapshotUnlocked(*HttpListenerDrainState lds, Counter c) {
        list<Http2PollOperation> h2ops = ();
        list<Socket> idle_socks = ();
        list<Socket> fused_socks = ();
        list<HttpSseStreamPollOperation> sse_ops = ();
        list<string> conn_keys = ();
        foreach string uh in (keys connections) {
            hash<HttpActiveConnectionInfo> ci = connections{uh};
            if (lds && stateOfEntryUnlocked(uh, ci) !== lds) {
                continue;
            }
            if (ci.state == HttpConnectionState::Http3 || ci.state == HttpConnectionState::Http3Sending) {
                continue;
            }
            push conn_keys, uh;
            if (!ci.drain_token) {
                ci.drain_token = HttpDrainToken::make(c);
                putConnUnlocked(uh, ci);
            } else if (!ci.drain_token.counts(c)) {
                # the token is shared by every copy of the entry
                ci.drain_token.add(c);
            }
            if (ci.stream_op instanceof Http2PollOperation) {
                push h2ops, cast<Http2PollOperation>(ci.stream_op);
                continue;
            }
            if (*HttpSseStreamPollOperation sse_op = getSseOperation(ci)) {
                push sse_ops, sse_op;
                continue;
            }
            # an HTTP/1.1 keep-alive operation of a connection that carries requests ends after the response that
            # it sends instead of waiting for another request; not a long-lived connection (WebSocket, SSE, or a
            # response that starts one), which the server closes with its protocol's close
            switch (ci.state) {
                # a connection that waits for a request (or will after its response) is closed if none has
                # arrived, even one that has not had a request yet
                case HttpConnectionState::KeepAlive:
                case HttpConnectionState::ReadHeader:
                case HttpConnectionState::SendAndReadHeader:
                case HttpConnectionState::SendStreamAndReadHeader:
                    ci.sock.drainHttpConnection(True);
                    break;
                # a connection with a request in progress is closed after its response
                case HttpConnectionState::ReadBody:
                case HttpConnectionState::ResponseDelay:
                    ci.sock.drainHttpConnection();
                    break;
            }
            if (ci.state == HttpConnectionState::Idle) {
                push idle_socks, ci.sock;
            } else if (ci.state == HttpConnectionState::KeepAlive
                    || ci.state == HttpConnectionState::ReadHeader
                    || ci.state == HttpConnectionState::SendAndReadHeader
                    || ci.state == HttpConnectionState::SendStreamAndReadHeader) {
                # an operation that waits for a request is woken to see the drain: it closes the connection if no
                # request has arrived, and reads it otherwise
                push fused_socks, ci.sock;
            }
        }
        return {
            "h2ops": h2ops,
            "idle_socks": idle_socks,
            "fused_socks": fused_socks,
            "sse_ops": sse_ops,
            "keys": conn_keys,
        };
    }

    #! Returns the event stream of an HTTP/1.x connection: its operation, or the one that starts after its header
    private static *HttpSseStreamPollOperation getSseOperation(hash<HttpActiveConnectionInfo> ci) {
        if (ci.stream_op instanceof HttpSseStreamPollOperation) {
            return cast<HttpSseStreamPollOperation>(ci.stream_op);
        }
        if (ci.pending_stream_op instanceof HttpSseStreamPollOperation) {
            return cast<HttpSseStreamPollOperation>(ci.pending_stream_op);
        }
    }

    #! Ends the event streams of connections that drain, as they have no end that the drain could wait for (qore#9937)
    /** The data that was queued before is still sent, for which the drain waits; called without the lock

        @param streams the streams
    */
    private endDrainingSseStreams(*list<auto> streams) {
        foreach object sse in (streams) {
            try {
                sse.close();
            } catch (hash<ExceptionInfo> ex) {
                # the stream can also be deleted by another thread during the call, which ends it
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    logShutdownException("ending an event stream", ex);
                }
            }
        }
    }

    #! Ends the event stream of an HTTP/1.x connection that was registered after the drain started (qore#9937)
    /** The drain's snapshot of the connections did not have it

        @param ci the entry as it was written, which has a drain token if the connection drains
    */
    private endNewSseStream(hash<HttpActiveConnectionInfo> ci) {
        if (ci.drain_token && (*HttpSseStreamPollOperation sse_op = getSseOperation(ci))) {
            endDrainingSseStreams((sse_op,));
        }
    }

    #! Registers an event stream of an HTTP/2 or HTTP/3 connection, which a drain of the connection ends (qore#9937)
    /** @param uh the key of the connection
        @param listener the listener of the connection
        @param sse the stream

        @return @ref True if the connection drains already: the caller ends the stream
    */
    private:internal bool registerSseStream(string uh, *HttpServer::HttpListenerInterface listener,
            AbstractSseConnection sse) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoWriteLock al(m_pin);
        sse_streams{uh}{get_object_unique_hash(sse)} := sse;
        return draining && drainsConnUnlocked(conn_states{uh} ?? lookupListenerStateUnlocked(listener));
    }

    #! Removes an event stream of an HTTP/2 or HTTP/3 connection that has ended; see registerSseStream()
    private:internal deregisterSseStream(string uh, string id) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # nothing removes the entry later if the thread is canceled here
        defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            remove sse_streams{uh}{id};
            if (!sse_streams{uh}) {
                remove sse_streams{uh};
            }
        });
    }

    #! Returns the open event streams of HTTP/2 and HTTP/3 connections; the lock (m) must be held
    /** @param conn_keys the keys of the connections; no value for every connection
    */
    private list<AbstractSseConnection> getSseStreamsUnlocked(*list<string> conn_keys) {
        list<AbstractSseConnection> rv = ();
        foreach string uh in (conn_keys ?? (keys sse_streams)) {
            foreach string id in (keys sse_streams{uh}) {
                # the assignment takes a strong reference; a stream that was deleted is left out
                *AbstractSseConnection sse = sse_streams{uh}{id};
                if (sse) {
                    push rv, sse;
                }
            }
        }
        return rv;
    }

    #! Starts the drain of the connections taken by takeDrainSnapshotUnlocked(); called without the lock
    private startSnapshotDrain(hash<auto> snap) {
        map startH2Drain($1), snap.h2ops;
        endDrainingSseStreams(snap.sse_ops);
        foreach Socket sock in (snap.fused_socks) {
            wakeSocketIfPresent(sock, get_object_unique_hash(sock), "drain");
        }
        foreach Socket sock in (snap.idle_socks) {
            try {
                controller.cancelAndClose(sock);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("closing idle connection " + get_object_unique_hash(sock), ex);
            }
        }
    }

    #! Waits for a drain started with startDrain() to end
    /** The drain ends when every request dispatched to a handler has been answered and every connection that the
        drain counts has been closed; the wait is woken by the last of these events

        @param timeout_ms the maximum time to wait; 0 or a negative value waits indefinitely

        @return @ref True if the drain ended, @ref False if the timeout expired first or no drain was started

        @since HttpServerAsyncIo 1.0
    */
    bool waitDrain(timeout timeout_ms) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (!server_draining) {
            return False;
        }
        list<Counter> dispatches = getDispatchCounters();
        # a drain that waits in the thread of an HTTP/1.1 request that the controller dispatched (the stop of a server
        # that the request stops or releases) does not wait for that request, which ends only when this wait has
        # returned: its dispatch ends here (qore#6508)
        endOwnDispatch(dispatches);
        # the requests in handlers first: a connection that has one has no entry, and so no drain token, until its
        # dispatch ends, which gives it one
        return waitCounters(dispatches + (drain_conns,),
            timeout_ms > 0 ? clock_get_monotonic_us() + timeout_ms * 1000 : 0);
    }

    #! Returns the Counters of the HTTP/1.1 dispatches of this controller: its own and those of its listeners
    /** The HTTP/1.1 requests in handlers are counted by their listeners (qore#7692)
    */
    private list<Counter> getDispatchCounters() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        list<Counter> dispatches = (dispatch_count,);
        AutoReadLock al(m_pin);
        foreach HttpListenerDrainState lds in (listener_states.iterator()) {
            # a listener's Counter that was deleted is no value for its class type (qore#7760): it has no count to
            # wait for (qore#8005)
            *Counter c = lds.dispatch_count;
            if (c && c !== dispatch_count) {
                push dispatches, c;
            }
        }
        return dispatches;
    }

    #! Ends the count of the HTTP/1.1 dispatch that the current thread runs if one of the given Counters counts it
    /** A wait for a drain in the thread of a dispatch (the stop of a server or of a listener that the request stops
        or releases) does not wait for that dispatch, which ends only when the wait has returned (qore#6508)
    */
    private static endOwnDispatch(list<Counter> dispatches) {
        *Counter own = Priv::running_dispatch;
        if (!own) {
            return;
        }
        foreach Counter c in (dispatches) {
            if (own === c) {
                Priv::running_dispatch = NOTHING;
                own.dec();
                return;
            }
        }
    }

    #! @cond nodoc
    #! Ends the count of the HTTP/1.1 dispatch that the current thread runs if the given Counter counts it
    /** For a request that waits for a stop that waits for this request (see
        HttpListener::releaseCurrentRequestForStop())
    */
    static endCallerDispatch(Counter dispatches) {
        HttpAsyncSocketIoController::endOwnDispatch((dispatches,));
    }

    #! Returns @ref True if the given Counter counts the HTTP/1.1 dispatch that the current thread runs
    static bool isCallerDispatch(Counter dispatches) {
        return Priv::running_dispatch === dispatches;
    }
    #! @endcond

    #! Waits for each of the given Counters to reach zero, in order, until the deadline
    /** @param cs the Counters
        @param deadline_us the monotonic deadline in microseconds; 0 waits indefinitely

        @return @ref True if every Counter reached zero, @ref False if the deadline passed first
    */
    private static bool waitCounters(list<Counter> cs, int deadline_us) {
        foreach Counter c in (cs) {
            if (!deadline_us) {
                c.waitForZero();
                continue;
            }
            int remaining_ms = (deadline_us - clock_get_monotonic_us()) / 1000;
            if (remaining_ms <= 0) {
                if (c.getCount()) {
                    return False;
                }
                continue;
            }
            if (c.waitForZero(remaining_ms)) {
                return False;
            }
        }
        return True;
    }

    #! Ends the operation of an HTTP/3 listener at an accept-level completion if the listener drains or its stop has
    #! started (qore#5899, qore#7690)
    /** The end of the operation is recorded before its drain tokens are released, so that a drain of the server that
        starts meanwhile does not wait for it (see startDrain(), qore#8016)

        @return @ref True if the operation ends, and is not submitted again
    */
    private bool endH3AcceptOperation(string owner) {
        bool stops = stopsAccepting(owner);
        if (stops) {
            markH3OperationEnded(owner);
        }
        if (endH3Drain(owner) || stops) {
            if (!stops) {
                markH3OperationEnded(owner);
            }
            return True;
        }
        return False;
    }

    #! Records that the operation of an HTTP/3 listener has ended, and ends its drains (see endH3Drain())
    private endH3Operation(string owner) {
        markH3OperationEnded(owner);
        endH3Drain(owner);
    }

    #! Records that the operation of an HTTP/3 listener has ended, and is not submitted again (qore#8016)
    /** A drain of the server that starts afterwards does not wait for it (see startDrain()); only called when the
        operation ends
    */
    private markH3OperationEnded(string owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            if (*HttpListenerDrainState lds = listener_states{owner}) {
                lds.h3_op_ended = True;
            }
        });
    }

    #! Ends the drain of an HTTP/3 listener whose operation completed while draining
    /** Releases the drain token of the server's drain and that of a listener that stopped accepting (qore#7692)

        @return @ref True if the server or the listener drains, in which case the listener's operation is not
        submitted again
    */
    private bool endH3Drain(string owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (!draining && !h3_stop_tokens) {
            return False;
        }
        *HttpDrainToken token;
        *HttpDrainToken listener_token;
        bool rv = False;
        defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            token = remove h3_drain_tokens{owner};
            *HttpListenerDrainState lds = listener_states{owner};
            if (lds) {
                if (lds.h3_token) {
                    listener_token = remove lds.h3_token;
                    --h3_stop_tokens;
                }
                rv = lds.draining;
            }
            rv = rv || server_draining;
            # the operation is not submitted again: its end is recorded with the release of its tokens, so that a drain
            # of the server that starts afterwards does not wait for it (see startDrain(), qore#8016)
            if (rv && lds) {
                lds.h3_op_ended = True;
            }
        });
        # the tokens are released here, outside the lock: their destructors decrement the drains' Counters
        delete token;
        delete listener_token;
        return rv;
    }

    #! Drains an HTTP/1.x connection that was registered after the drain started (qore#7438)
    /** The drain's snapshot of the connections (startDrain()) did not have it: as for a connection that waits for a
        request in the snapshot, the operation that waits for its first request ends at once if none has arrived
        (and reads it otherwise), and is woken to see the drain
    */
    private drainNewH1Connection(Socket sock, string uh) {
        sock.drainHttpConnection(True);
        wakeSocketIfPresent(sock, uh, "drain");
    }

    #! Starts the drain of an HTTP/2 connection (a GOAWAY; the connection closes when its streams end)
    private startH2Drain(Http2PollOperation h2op) {
        try {
            h2op.startDrain();
        } catch (hash<ExceptionInfo> ex) {
            # a connection that is gone already needs no drain
            if (ex.err =~ /^SOCKET-/) {
                logIntern(LoggerLevel::DEBUG, "Async HTTP drain: HTTP/2 connection closed already: %s",
                    log_get_masked_exception_summary(ex));
            } else {
                logShutdownException("starting the drain of an HTTP/2 connection", ex);
            }
        }
    }

    #! Returns @ref True if a drain was started (see startDrain())
    /** @since HttpServerAsyncIo 1.0
    */
    bool isDraining() {
        return server_draining;
    }

    #! Returns the entry of a connection to write while the server drains; the lock (m) must be held
    /** While the server drains, every write of a connection's entry gives the entry the drain token of the entry
        that it replaces (or a new one), so a connection is counted by the drain until it has no entry any more (see
        HttpDrainToken).  Every write of an entry is made as
        <tt>connections{uh} @= (draining ? withDrainToken(uh, ci) : ci)</tt>, so that a server that does not drain
        pays one test of the flag and no call

        @return the entry to write
    */
    private hash<HttpActiveConnectionInfo> withDrainToken(string uh, hash<HttpActiveConnectionInfo> ci) {
        # a connection of a listener that does not drain, while only other listeners drain (qore#7692)
        *HttpListenerDrainState lds = stateOfEntryUnlocked(uh, ci);
        if (!drainsConnUnlocked(lds)) {
            return ci;
        }
        switch (ci.state) {
            # an HTTP/3 listener's entry is counted by the listener's token (see h3_drain_tokens)
            case HttpConnectionState::Http3:
            case HttpConnectionState::Http3Sending:
                return ci;
            # an HTTP/1.1 connection that was written after the drain started: its keep-alive operation must end after
            # its response too (see startDrain()); a new connection that waits for its first request is drained by its
            # registration after this (drainNewH1Connection(), level 2: closed if no request has arrived, qore#7438)
            case HttpConnectionState::KeepAlive:
            case HttpConnectionState::ReadBody:
            case HttpConnectionState::SendAndReadHeader:
            case HttpConnectionState::SendStreamAndReadHeader:
            case HttpConnectionState::ResponseDelay:
                ci.sock.drainHttpConnection();
                break;
        }
        if (!ci.drain_token) {
            ci.drain_token = connections{uh}.drain_token ?? HttpDrainToken::make();
        }
        addDrainCountersUnlocked(ci.drain_token, lds, uh);
        return ci;
    }

    #! Writes an entry into #connections while preserving any active connection slot and applying drain tokens
    private hash<HttpActiveConnectionInfo> putConnUnlocked(string uh, hash<HttpActiveConnectionInfo> ci) {
        bool claimed_in_flight = False;
        if (!ci.conn_slot) {
            *HttpConnectionSlot slot = connections{uh}.conn_slot;
            if (!slot && in_flight_slots) {
                slot = in_flight_slots{uh}.slot;
                claimed_in_flight = exists slot;
            }
            if (slot) {
                ci.conn_slot = slot;
            }
        } else if (in_flight_slots) {
            claimed_in_flight = in_flight_slots.hasKey(uh);
        }
        hash<HttpActiveConnectionInfo> rv = (connections{uh} @= (draining ? withDrainToken(uh, ci) : ci));
        if (claimed_in_flight) {
            remove in_flight_slots{uh};
        }
        return rv;
    }

    #! Clears an in-flight connection slot entry if it still belongs to the given dispatch ID
    private:internal static clearInFlightSlotOf(*HttpAsyncSocketIoController ctrl, string uh, int slot_id) {
        if (!slot_id || !ctrl) {
            return;
        }
        # a cancelled thread gives the slot back, too: the connection would count for its listener until the listener is
        # removed
        defer_thread_cancel(sub () {
            try {
                RWLock m_pin = ctrl.m;
                AutoWriteLock al(m_pin);
                if (ctrl.in_flight_slots{uh}.id == slot_id) {
                    remove ctrl.in_flight_slots{uh};
                }
            } catch () {
            }
        });
    }

    #! Registers a listener's shared connection counter before addListener() / addQuicListener()
    private:internal registerListenerConnectionLimit(Socket listener, HttpConnectionLimit conn_limit) {
        RWLock m_pin = m;
        string lhash = get_object_unique_hash(listener);
        AutoWriteLock al(m_pin);
        pending_conn_limits{lhash} = conn_limit;
    }

    #! Removes an unconsumed pending connection counter on setup error
    private:internal unregisterListenerConnectionLimit(Socket listener) {
        RWLock m_pin = m;
        string lhash = get_object_unique_hash(listener);
        AutoWriteLock al(m_pin);
        remove pending_conn_limits{lhash};
    }

    #! Logs a rate-limited warning when a listener reaches its connection limit; called without #m held
    private logConnectionLimitRefused(hash<HttpListenerInfo> linfo, string owner, int suppressed) {
        int max_conn = linfo.conn_limit.getMaxConnections();
        int active = linfo.conn_limit.getActiveCount();
        logIntern(LoggerLevel::WARN,
            "Connection limit reached on listener %s (%d/%d active connections): closing TCP connection%s",
            linfo.desc ?? owner, active, max_conn,
            suppressed > 0
                ? sprintf(" (%d refusal%s suppressed since the previous warning)", suppressed,
                    suppressed == 1 ? "" : "s")
                : "");
    }

    #! Returns @ref True if a connection of a listener with the given drain state drains: the server drains, or its
    #! listener (qore#7692); only called while #draining is set
    private bool drainsConnUnlocked(*HttpListenerDrainState lds) {
        return server_draining || (lds && lds.draining);
    }

    #! Returns @ref True if a connection of the given listener drains; only called while #draining is set, without the
    #! lock (see drainsConnUnlocked())
    private bool drainsConn(*HttpServer::HttpListenerInterface listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (server_draining) {
            return True;
        }
        AutoReadLock al(m_pin);
        *HttpListenerDrainState lds = stateOfListenerUnlocked(listener);
        return lds && lds.draining;
    }

    #! Returns the drain state of the listener of a connection's entry; the lock must be held; only called on the paths
    #! of a drain or of a stop of a listener, which search the few listeners
    private *HttpListenerDrainState stateOfEntryUnlocked(string uh, hash<HttpActiveConnectionInfo> ci) {
        return conn_states{uh} ?? stateOfListenerUnlocked(ci.listener);
    }

    #! Returns the drain state of a listener (the listener object of a connection's entry); the lock must be held; only
    #! called on the paths of a drain or of a stop of a listener
    private *HttpListenerDrainState stateOfListenerUnlocked(*HttpServer::HttpListenerInterface listener) {
        if (!listener) {
            return;
        }
        foreach HttpListenerDrainState lds in (listener_states.iterator()) {
            if (lds.listener_obj == listener) {
                return lds;
            }
        }
    }

    #! Returns @ref True if the connections of the given listener were closed (see closeListenerConnections()); the
    #! lock must be held
    private bool listenerClosedUnlocked(*HttpServer::HttpListenerInterface listener) {
        *HttpListenerDrainState lds = stateOfListenerUnlocked(listener);
        return lds && lds.closed;
    }

    #! Returns the drain state of a listener (a TCP listener or the HttpListenerInterface of a QUIC listener) by its
    #! registration; the lock must be held
    private *HttpListenerDrainState lookupListenerStateUnlocked(*HttpServer::HttpListenerInterface listener) {
        if (!listener) {
            return;
        }
        string lh = get_object_unique_hash(listener);
        if (listener_states{lh}) {
            return listener_states{lh};
        }
        if (*string qh = quic_listener_hash_by_http_listener{lh}) {
            return listener_states{qh};
        }
    }

    #! Makes a drain token count the connection for every drain that runs for it; the write lock must be held
    /** @param token the connection's token, shared by every copy of its entry
        @param lds the drain state of the connection's listener
        @param uh the key of the connection
    */
    private addDrainCountersUnlocked(HttpDrainToken token, *HttpListenerDrainState lds, string uh) {
        if (server_draining && !token.counts(drain_conns)) {
            token.add(drain_conns);
        }
        # not for a connection that the listener's drain does not count (see endOwnStreamConnection())
        if (lds && lds.draining && !lds.exempt{uh} && !token.counts(lds.drain_conns)) {
            token.add(lds.drain_conns);
        }
    }

    #! Ends the dispatch of an HTTP/1.1 request to a handler while the server drains (see dispatch_count)
    /** Called after the result has been handled, when the connection has its entry again or is closed: the entry
        gets a drain token first, so that the drain counts the connection before the dispatch stops counting it.  A
        dispatch that ends while the server does not drain only decrements dispatch_count, which the caller does
        itself, so that it pays no call
    */
    private endDispatch(string uh, Counter dispatch_counter) {
        if (draining) {
            # pinned where it is taken: see @ref httpasyncio_lock_pin
            RWLock m_pin = m;
            AutoWriteLock al(m_pin);
            *hash<HttpActiveConnectionInfo> ci = connections{uh};
            if (ci && !ci.drain_token && drainsConnUnlocked(stateOfEntryUnlocked(uh, ci))) {
                putConnUnlocked(uh, ci);
            }
        }
        dispatch_counter.dec();
    }

    #! Stops the controller: its listeners and connections are closed, and its handler pool is stopped
    /** The result of an HTTP/1.1 request that is handled after the stop (a request that stopped the controller in its
        handler) is answered, and its connection is closed after the response.  A stop of a stopped controller, as by
        its destructor, cancels the operations that such a result left (the lingering close of its connection) and
        closes their connections; nothing is registered after it until the controller is started again (qore#8088)

        A stop that starts while another thread stops the controller joins that stop (qore#8109): it returns when that
        stop has ended, except in a callback of the async I/O controller, which that stop waits for, where it returns
        at once (it frees nothing); in a task of the handler pool, the task no longer counts as an active task of the
        pool, so that the stop does not wait for it.  The destructor of the controller returns only when a stop in
        progress has ended, so that the controller's members are not freed under that stop, also in a callback: it
        waits outside the flushes of the callbacks made by the thread of that stop
        (@ref Qore::AsyncIoController::waitOutsideCallback(), qore#8182), which do not wait for the callback; the
        flushes of other threads still wait for it.  So a controller must not be deleted (or released for the last
        time) in a callback that a task of its handler pool waits for while another thread stops it: the stop waits for
        the task, which waits for the callback.  A stop that waited for a stop in progress stops the controller again
        if it was started after the stop in progress started (in another thread, before this stop or while it waited).

        Every stop, also one that joins a stop in progress, waits for the submissions of connection operations that
        passed their stopping check before it, so that none is made after the stop cancelled the connections'
        operations or into a deleted controller (qore#8097); a stop made in code that a submission calls (of any
        controller) releases the counts of the thread's submissions while it runs, so that no two stops, and no stop
        and a wait for it, wait for each other; such a submission checks its controller again when it resumes, and is
        refused if the controller was stopped, started again after a stop, or deleted meanwhile.

        The stop runs with thread cancellation deferred, so it also completes in a cancelled thread; the cancellation
        is raised at the next cancellation point after it.  The stop therefore cannot be cancelled for its whole
        duration: a request handler that does not return keeps it, and the thread that runs it, waiting
    */
    stop() {
        # the stop runs with thread cancellation deferred, so that it completes in a cancelled thread: each lock and
        # wait of the stop is a cancellation point, which raised the cancellation again there and skipped the rest of
        # the stop, leaving the controller partly stopped; the cancellation is raised at the first cancellation point
        # after the stop (qore#8109).  The destructor of the controller runs with the cancellation deferred already.
        # The deferral is refused only for code that is not the module's own, which this closure is; if it is
        # refused nevertheless, the stop runs without it
        bool ran;
        try {
            defer_thread_cancel(sub () {
                ran = True;
                stopDeferred();
            });
        } catch (hash<ExceptionInfo> ex) {
            if (ran) {
                rethrow;
            }
            stopDeferred();
        }
    }

    #! Stops the controller (see stop()); raises no exception
    private:internal stopDeferred() {
        # pinned for the method (see @ref httpasyncio_lock_pin) in the first try block, as the stop raises no exception
        *RWLock m_pin;
        # a stop that a submission of a connection operation runs in its thread (from code that the submission calls)
        # releases the counts of the thread's submissions while it runs: a stop waits for the counted submissions (see
        # waitConnectionSubmissions()), and this thread, which runs a stop, does not make its submissions until the
        # stop has returned, so no stop waits for it, and no two stops wait for each other (qore#8097); this includes
        # a stop that joins a stop in progress (joinStop(), qore#8109), whose wait the stop in progress would
        # otherwise wait for
        *hash<HttpReleasedSubmissionsInfo> held = releaseThreadSubmissions();
        on_exit if (held) {
            restoreThreadSubmissions(held);
        }
        # the number of stops of the stopped controller before this stop (see below)
        int repeated_before;
        try {
            m_pin = m;
            AutoReadLock al(m_pin);
            repeated_before = repeated_stops;
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "reading the stop count", ex);
        }
        # how the stop ran: it stopped the running controller, joined a stop in progress, or found the controller
        # stopped already
        int how = StopJoined;
        # True if this stop claimed the stop of the running controller (stop_running)
        bool claimed;
        try {
            how = stopIntern(\claimed);
        } catch (hash<ExceptionInfo> ex) {
            # a stop that did not claim the stop has nothing to end
            how = claimed ? StopRan : StopJoined;
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "stopping controller", ex);
        }
        # a stop that joined the stop in progress leaves the end of the stop to it
        if (how == StopJoined) {
            return;
        }
        # logged before the stops that joined this one are woken below: one of them can delete the controller
        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO, "HttpAsyncSocketIoController stopped");
            }
        }
        # Reset stopping flag so that the result of a request handled after the stop can still be answered (its
        # connection is closed after the response, see closesAfterResult()); a stop of a stopped controller keeps it
        # set until start(), as nothing would cancel what is registered after it, also when it ran in another thread
        # while this stop ended (qore#8088)
        try {
            AutoWriteLock al(m_pin);
            # the stops that joined this one end with it (qore#8109); first, so that it is done also when a step below
            # fails
            if (how == StopRan) {
                stop_running = False;
                remove stop_tid;
                stop_cond.broadcast();
            }
            if (how == StopRan && repeated_stops == repeated_before) {
                stopping = False;
            }
            draining = False;
            server_draining = False;
            listener_drains = 0;
            h3_stop_tokens = 0;
            h3_drain_tokens = {};
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "resetting shutdown flag", ex);
        }
    }

    #! Waits for the stop of the running controller that runs in another thread (see stopIntern(), qore#8109)
    /** The stop that runs waits for the tasks of the handler pool and for the callbacks of the async I/O controller
        (it flushes them):
        - in a callback, this stop returns at once, and the stop that runs ends when the callback has returned; except
          in the destructor, which must not free the controller while the stop that runs uses it: it waits outside
          the flushes of the callbacks made by the thread of the stop that runs
          (@ref Qore::AsyncIoController::waitOutsideCallback(), qore#8182), which do not wait for the callback, which
          resumes when that stop has ended
        - in a task of the handler pool, the task no longer counts as an active task of the pool, and the stop that
          runs does not wait for the task's worker (see beginTaskStopWait()); this stop returns when the stop that
          runs has ended
        - in another thread, this stop returns when the stop that runs has ended
        - in the thread of the stop that runs (a destructor or a log appender that the stop runs stops the controller
          again), this stop returns at once, as a stop of a stopped controller

        A task of the pool cannot wait while the stop that runs stops the pool in its own thread (no thread could be
        started for it, see waitPoolStop()): it returns at once then, except in the destructor, which waits (the two
        wait for each other, as before qore#8109)

        Raises no exception that it does not catch: the stop runs with thread cancellation deferred.  If the wait
        raises an exception (it takes a lock and waits on a Condition with the cancellation deferred, so it does not in
        practice), the stop is waited for once more without waitOutsideCallback(), so that the destructor does not
        return before the stop has ended

        @return @ref True if this stop waited for the stop that runs, and the controller was started after that stop
        started (before this stop started, or while it waited): the caller stops it again
    */
    private:internal bool joinStop() {
        # pinned for the method, with the Condition of the wait: see @ref httpasyncio_lock_pin; the wait below wakes
        # when the stop that runs has ended, and the destructor can return (and the members be freed) while this
        # thread takes the lock again, so the lock and the Condition are used through the pins after the wake.  The
        # callers (stopIntern(), stopDeferred()) pin the lock too, so this pin of the lock repeats theirs and keeps the
        # method correct on its own; the pin of the Condition is what keeps the Condition alive while its wait takes
        # the lock again
        RWLock m_pin = m;
        Condition cond_pin = stop_cond;
        # the number of starts when the stop that runs started
        int gen;
        # the thread of the stop that runs, whose flushes of the callbacks do not wait for a destructor in a callback
        int flusher_tid;
        {
            AutoReadLock al(m_pin);
            if (!stop_running) {
                return False;
            }
            gen = stop_gen;
            flusher_tid = stop_tid;
            # the stop that runs stops the controller again in its own thread: it would wait for itself
            if (flusher_tid == gettid()) {
                return False;
            }
        }
        bool in_callback;
        try {
            in_callback = AsyncIoController::inCallback();
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "checking for a callback", ex);
        }
        # a stop in a callback returns at once (it frees nothing), and the stop that runs ends when the callback has
        # returned; the destructor waits (see below)
        if (in_callback && destructor_tid != gettid()) {
            return False;
        }
        int task = beginTaskStopWait(False);
        # the wait of the task normally ends in the wait below, with its lock held, so that nothing takes the lock
        # after the wait (the controller can be deleted then); only a wait that did not reach that point ends here
        on_exit if (task == TaskWaits) {
            endTaskStopWait();
        }
        if (task == TaskCannotWait && destructor_tid != gettid()) {
            return False;
        }
        # test hook (a debug build of the library only)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("join-wait");
        }
        code<bool()> wait = bool sub () {
            AutoWriteLock al(m_pin);
            while (stop_running) {
                cond_pin.wait(m_pin);
            }
            # test hook (a debug build of the library only): the wait has ended, with the lock held (qore#8166)
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
                callStopPhaseHook("join-woken");
            }
            # the wait of the task ends here, once (the code can run twice, see below)
            if (task == TaskWaits) {
                --stop_task_waiters;
                task = TaskNone;
            }
            return start_gen != gen;
        };
        # in a callback of the async I/O controller (the destructor), the flushes of the stop that runs do not wait for
        # this callback while it waits, as they would wait for this wait (qore#8182); elsewhere the code is just called
        try {
            return AsyncIoController::waitOutsideCallback(flusher_tid, wait);
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "waiting for the stop in progress", ex);
        }
        # the destructor must not return before the stop has ended: it is waited for here, also if the wait above
        # started and failed
        try {
            return wait();
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "waiting for the stop in progress again", ex);
        }
        return False;
    }

    #! Ends the counts of the work that the calling task of the handler pool runs, for a wait for a stop of the
    #! controller in another thread; returns @ref TaskWaits if the caller is such a task, which calls
    #! endTaskStopWait() when its wait has ended (qore#8109)
    /** The task no longer counts as an active task of the pool, as when it stops the controller itself, and is
        registered as a task that waits for a stop: the stop that runs, or that starts while the task waits, does not
        wait for the task's worker (see waitPoolStop()).  Raises no exception that it does not catch

        @param end_dispatch if @ref True, the HTTP/1.1 dispatch of this controller that the task runs, if any, ends too,
        as for a drain in the thread of the dispatch (see waitDrain()): for a wait for the stop of a server, which
        waits for the dispatches of its listeners

        @return @ref TaskNone if the caller is not a task of the handler pool, @ref TaskWaits if it is and is
        registered, @ref TaskCannotWait if it is and the stop that runs stops the pool in its own thread (see
        waitPoolStop()), which waits for the task; the task is not registered and its counts are kept then
    */
    private:internal int beginTaskStopWait(bool end_dispatch) {
        # nothing if the pool was deleted: the caller is no task of it then
        *Priv::HttpHandlerPool pool = handler_pool;
        if (!pool || Priv::running_handler_pool !== pool) {
            return TaskNone;
        }
        # registered first, with the decision of waitPoolStop() under the same lock
        {
            # pinned where it is taken (only in a task of the handler pool): see @ref httpasyncio_lock_pin
            RWLock m_pin = m;
            AutoWriteLock al(m_pin);
            if (pool_wait_direct) {
                return TaskCannotWait;
            }
            ++stop_task_waiters;
            if (pool_stop_wait) {
                pool_stop_wait.release();
            }
        }
        # the count is not given back when the wait ends: the task resumes after the stop, as after a stop that runs
        # in a task (see stopIntern())
        if (*Counter count = Priv::handler_task_count) {
            Priv::handler_task_count = NOTHING;
            count.dec();
        }
        # only a dispatch of this controller: the thread's dispatch can be one of another server's request that deletes
        # this server
        if (end_dispatch) {
            endOwnDispatch(getDispatchCounters());
        }
        return TaskWaits;
    }

    #! Ends a wait registered with beginTaskStopWait(); raises no exception that it does not catch
    private:internal endTaskStopWait() {
        # the controller can have been deleted (the wait of a stop that ended with an error): the pin, the lock and the
        # count are in the try block
        try {
            defer_thread_cancel(sub () {
                # pinned for the method: see @ref httpasyncio_lock_pin
                RWLock m_pin = m;
                AutoWriteLock al(m_pin);
                --stop_task_waiters;
            });
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! @cond nodoc
    #! Calls code that waits for a stop of the server of this controller that runs in another thread (qore#8109)
    /** For a server whose destructor waits for its stop in progress: in a task of the handler pool, the stop would
        wait for the task, whose wait would not end.  The task no longer counts as an active task of the pool, nor its
        HTTP/1.1 dispatch, and the stop of the controller does not wait for the task's worker (see
        beginTaskStopWait()).  In a callback of the async I/O controller (an inline request), the stop would wait for
        the callback in its flushes of the callbacks, and for the request's HTTP/1.1 dispatch: the dispatch no longer
        counts, and the code waits outside the flushes of the callbacks
        (@ref Qore::AsyncIoController::waitOutsideCallback(), qore#8182).  In another thread, the code is just called.
        In code that a submission of a connection operation calls (of this or another controller), the counts of the
        thread's submissions are released while the code waits, as for a stop made there (see stop(), qore#8097): the
        stop of the server stops this controller, whose stop waits for the counted submissions.

        @param wait the code that waits for the stop
        @param flusher_tid the thread of the stop of the server, whose flushes of the callbacks do not wait for the
        calling callback while it waits; if not set, the code is just called
    */
    waitForStopInProgress(code<nothing()> wait, *int flusher_tid) {
        # the stop of the server waits for the submissions of this controller that passed their check: those of this
        # thread are released while it waits for the stop (qore#8097)
        *hash<HttpReleasedSubmissionsInfo> held = releaseThreadSubmissions();
        on_exit if (held) {
            restoreThreadSubmissions(held);
        }
        # a task that the stop of the pool in the stop's own thread waits for (no thread could be started for it, see
        # waitPoolStop()) waits as well: the destructor must not return before the stop has ended
        int task = beginTaskStopWait(True);
        on_exit if (task == TaskWaits) {
            endTaskStopWait();
        }
        # the dispatch of an inline request (or of the preparation of a request) of this controller that the calling
        # callback runs ends here, as in a task (qore#8182); the request resumes after the stop, which no longer waits
        # for it.  Only a dispatch of this controller: the thread's dispatch can be one of another server's request
        # that deletes this server
        if (task == TaskNone) {
            endOwnDispatch(getDispatchCounters());
        }
        if (!flusher_tid) {
            wait();
            return;
        }
        try {
            AsyncIoController::waitOutsideCallback(flusher_tid, wait);
            return;
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                "waiting for the stop of the server in progress", ex);
        }
        # the destructor of the server must not return before the stop has ended: it is waited for here, also if the
        # wait above started and failed
        wait();
    }
    #! @endcond

    #! Stops the controller; returns how (see stopDeferred()): @ref StopRan if it stopped the running controller,
    #! @ref StopRepeated if the controller was stopped already, @ref StopJoined if it joined a stop in progress
    private:internal int stopIntern(reference<bool> claimed) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # Set stopping flag first — prevents handler tasks from submitting new operations
        # Copy keys under lock, then cancel without holding the lock
        # to avoid deadlock with controller callbacks that also acquire m
        *list<string> listener_keys;
        *list<Socket> conn_sockets;
        *list<string> conn_keys;
        *hash<string, hash<HttpListenerInfo>> detached_listeners;
        *hash<string, hash<HttpActiveConnectionInfo>> detached_connections;
        *hash<string, hash<HttpActiveConnectionInfo>> race_connections;
        *list<int> delayed_response_timer_ids;
        list<int> accept_timer_ids = ();
        # Snapshot stream_ops separately so we can call abort() on H2/H3 stream
        # poll operations whose handler-thread closure still holds a reference
        # (the controller's cancelByOwner / cancelAndClose below cancels only
        # ops that are currently in the controller cache; an op that has been
        # Phase3-REMOVE'd after a headers-only dispatch is not in the cache,
        # so without an explicit abort() its clearStreamQueues() never runs
        # until the handler closure releases its ref — which happens only
        # after the handler's body_queue.get() times out 30s later, blocking
        # handler_pool.stopWait() for that full duration).
        *list<AbstractPollOperation> stream_ops_to_abort;
        # the drain tokens of HTTP/3 listeners that stopped accepting
        list<HttpDrainToken> h3_listener_tokens = ();

        # the connections of a stopped controller (see below)
        *hash<string, hash<HttpActiveConnectionInfo>> left_connections;
        # True if the controller was stopped already
        bool repeated;
        # True if a stop of the running controller runs in another thread
        bool join;
        {
            AutoWriteLock al(m_pin);
            # Guard against multiple stop() calls (e.g., explicit stop + destructor)
            if (pool_stopped) {
                # the stopped controller keeps no connection for another request, but the response of a request
                # handled after the stop is sent, and its connection closed, with operations that it registers (they
                # hold the controller until their completions have run, qore#6967): they are cancelled, and their
                # connections closed, so that none completes into a deleted controller; nothing is registered after
                # this stop, which keeps the stopping flag set until start(), also when the first stop returns after
                # it (see stop(), qore#8088)
                repeated = True;
                ++repeated_stops;
                stopping = True;
                if (connections) {
                    left_connections = connections;
                    connections = {};
                }
                in_flight_slots = {};
                pending_conn_limits = {};
            } else if (stop_running) {
                # two stops of the running controller at the same time waited for each other: one in a callback of the
                # async I/O controller waited for the tasks of the handler pool, and one in a task of the pool for the
                # callbacks; this stop joins the stop that runs (qore#8109)
                join = True;
            } else {
                # cleared at the end of the stop (see stopDeferred())
                stop_running = True;
                stop_tid = gettid();
                stop_gen = start_gen;
                claimed = True;
                stopping = True;
                has_been_stopped = True;
                # the entries of all connections are removed below: a completion that read the entry of its connection
                # before, and registers the connection again or dispatches its request after, finds it gone, as for a
                # connection of a removed listener (see connectionRefusedUnlocked() and dispatchRefusedUnlocked(),
                # qore#8128)
                have_removed_listeners = True;
                listener_keys = keys listeners;
                if (connections) {
                    conn_keys = keys connections;
                    conn_sockets = ();
                    stream_ops_to_abort = ();
                    foreach string uh in (conn_keys) {
                        hash<HttpActiveConnectionInfo> cinfo =
                            cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                        if (cinfo.state != HttpConnectionState::Http3
                                && cinfo.state != HttpConnectionState::Http3Sending) {
                            push conn_sockets, cinfo.sock;
                        }
                        if (cinfo.stream_op) {
                            push stream_ops_to_abort, cinfo.stream_op;
                        }
                    }
                }
                detached_listeners = listeners;
                # the drains of the listeners end with the stop: their HTTP/3 tokens are released below, outside the
                # lock, so that a wait for the drain of a listener returns (qore#7692)
                foreach HttpListenerDrainState lds in (listener_states.iterator()) {
                    lds.closed = True;
                    if (lds.h3_token) {
                        push h3_listener_tokens, remove lds.h3_token;
                    }
                }
                listener_states = {};
                conn_states = {};
                h3_stop_tokens = 0;
                detached_connections = connections;
                if (delayed_responses) {
                    delayed_response_timer_ids = ();
                    foreach hash<HttpDelayedResponseInfo> delayed in (
                            hash_values(delayed_responses)) {
                        if (delayed.timer_id) {
                            delayed_response_timer_ids += delayed.timer_id;
                        }
                    }
                    delayed_responses = {};
                }
                listeners = {};
                quic_listener_hash_by_http_listener = {};
                connections = {};
                pending_conn_limits = {};
                accept_counts = {};
            }
            # the delayed accept operations and the series of accept errors of the listeners end with a stop, also with
            # a repeated one: a timer that a late accept error armed after the first stop must not outlive the
            # controller (qore#8029, qore#8088)
            foreach string owner in (keys accept_timers) {
                accept_timer_ids += takeAcceptTimers(owner);
            }
            accept_backoff.clear();
            h3_logged_errors = {};
            handshake_failures.clear();
        }
        # cancelled outside the lock, before the repeated stop returns
        cancelAcceptTimers(accept_timer_ids);
        # the submissions that passed their stopping check before the flag was set are made before the operations are
        # cancelled below, so that none is submitted after the cancellation (qore#8097)
        waitConnectionSubmissions();
        if (repeated) {
            if (left_connections) {
                cancelLeftConnections(left_connections);
            }
            # the first stop can still run, after its stop of the handler pool: a stop of the stopped controller
            # returns when it has ended, so that the destructor does not free the controller under it (qore#8109); if
            # the controller was started again after the first stop started, it is stopped again
            if (joinStop()) {
                # stopped as a running controller: this stop no longer counts as a stop of the stopped controller,
                # which would keep the stopping flag set after the stop (see stopDeferred())
                {
                    AutoWriteLock al(m_pin);
                    --repeated_stops;
                }
                return stopIntern(\claimed);
            }
            return StopRepeated;
        }
        if (join) {
            # the controller is stopped again if it was started after the stop in progress started (qore#8109)
            if (joinStop()) {
                return stopIntern(\claimed);
            }
            return StopJoined;
        }
        # released outside the lock: their destructors decrement the Counters of the drains
        h3_listener_tokens = ();
        logIntern(LoggerLevel::INFO, "Async HTTP controller stopping: closing %d connection(s)", conn_keys.size());
        # the requests that still wait for a handler are refused while their connections can tell the clients; one that
        # arrives later is refused at once
        places.refuseWaiting(NOTHING, True);
        foreach int timer_id in (delayed_response_timer_ids) {
            try {
                controller.cancelTimer(timer_id);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                    "cancelling delayed response timer " + timer_id.toString(), ex);
            }
        }
        # Tell each HTTP/2 client that the connection is closing before it is aborted: the GOAWAY frame gives the last
        # stream processed, so the client knows which requests it can retry elsewhere (RFC 9113 section 6.8).  The
        # frame is written on the connection's I/O thread, which the abort below would otherwise race (qore#5899)
        if (stream_ops_to_abort) {
            foreach AbstractPollOperation sop in (stream_ops_to_abort) {
                if (sop instanceof Http2PollOperation) {
                    try {
                        cast<Http2PollOperation>(sop).sendShutdownGoaway();
                    } catch (hash<ExceptionInfo> ex) {
                        # a connection that is gone already needs no GOAWAY
                        if (ex.err =~ /^SOCKET-/) {
                            logIntern(LoggerLevel::DEBUG, "Async HTTP shutdown: no HTTP/2 GOAWAY sent on a closed "
                                "connection: %s", log_get_masked_exception_summary(ex));
                        } else {
                            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "sending HTTP/2 GOAWAY", ex);
                        }
                    }
                }
            }
        }
        # Abort each stream_op so its clearStreamQueues() fires immediately,
        # pushing NOTHING sentinels onto any registered body_queue and
        # unblocking handler threads stuck in body_queue.get(timeout).
        # Wrapped in try/catch because abort() on an already-aborted op
        # raises HTTP2-STATE-ERROR / HTTP3-STATE-ERROR.
        if (stream_ops_to_abort) {
            foreach AbstractPollOperation sop in (stream_ops_to_abort) {
                try {
                    sop.abort();
                } catch (hash<ExceptionInfo> ex) {
                    HttpAsyncSocketIoController::logShutdownExceptionOf(self, "aborting stream operation", ex);
                }
            }
        }
        # Cancel the lazy host resume notifier (if any) before flushing callbacks (qore#9767)
        stopServerResumeNotifier();
        # Signal persistent queues to exit their dedicated loops
        try {
            signalPersistentQueuesToClose();
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "signalling persistent queues", ex);
        }
        foreach string lhash in (listener_keys) {
            try {
                controller.cancelByOwner(lhash);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "cancelling listener owner " + lhash, ex);
            }
        }
        # Cancel connection operations by their owner key (= connection unique hash).
        # For QUIC/HTTP/3 connections the cache key and owner are the connection
        # unique hash (e.g., "HASH:quic:SESSION_ID"), NOT the raw socket hash, so
        # controller.cancel(sock) would miss them.  cancelByOwner(uh) matches the
        # owner field set by submitConnectionOpIntern().
        foreach string uh in (conn_keys) {
            try {
                controller.cancelByOwner(uh);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "cancelling connection owner " + uh, ex);
            }
        }
        # Also cancel and close by socket for non-QUIC connections
        # (HTTP/1.x, HTTP/2) where the cache key is the socket unique hash.
        # HTTP/3 is intentionally skipped here because QUIC sessions share the
        # listener UDP socket; closing one logical connection would break the
        # other sessions on the listener.
        foreach Socket sock in (conn_sockets) {
            try {
                controller.cancelAndClose(sock);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                    "cancelling and closing connection socket " + get_object_unique_hash(sock), ex);
            }
        }
        # before the wait below, which waits for the completions
        reportSentResponses(detached_connections);
        # Wait for all pending onComplete/abort callbacks to be processed before
        # stopping the handler pool. Cancelled WebSocket operations have their
        # onComplete dispatched asynchronously via QoreCallDispatcher. The handler
        # threads are blocked on done.waitForZero() until onComplete signals them.
        # Without this flush, handler_pool.stopWait() deadlocks.
        try {
            flushStoppedOwners(listener_keys, conn_keys);
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "flushing cancellation callbacks", ex);
        }

        # the SSE streams of the stopped connections have ended: their close callbacks run on the handler pool, which
        # the stop below waits for (qore#5758)
        endSseStreams(detached_connections);
        foreach hash<HttpListenerInfo> linfo in (detached_listeners.iterator()) {
            notifyH3StreamsEnded(linfo.h3op);
        }

        # Wait for in-flight handler tasks to complete; the stopping flag prevents
        # them from submitting new operations to the controller
        *Priv::HttpHandlerPool pool = handler_pool;
        if (!pool) {
            # the pool was deleted: its tasks have ended or were canceled; mark for recreation in start()
            pool_stopped = True;
        } else if (Priv::running_handler_pool === pool) {
            Counter peers = pool.active;
            # This task resumes when stop returns. Other tasks that enter stop also surrender their count.
            if (Priv::handler_task_count) {
                Priv::handler_task_count = NOTHING;
                peers.dec();
            }
            # this thread runs a task of the handler pool (a request stopped its server, or released the last
            # reference to it): the pool's stop waits for all of its workers, this one included, whose task ends only
            # when this stop has returned, so the pool is stopped in a thread of its own, which waits for them
            # (qore#6508)
            *LoggerInterface stop_logger = logger;
            try {
                # work of the module cleanup that stops the pool hands itself over to the thread that stops it
                # (qore#7339); wrapped here, in this thread, as background evaluates its expression in the new
                # thread; the call is created by a static method, as this stop can run in the destructor, where a
                # closure created here would refer to the object being destroyed, which background refuses
                code<nothing()> stop_pool = AsyncIoController::wrapModuleCleanupWork(
                    HttpAsyncSocketIoController::getPoolStop(pool, stop_logger, log_callback));
                background stop_pool();
            } catch (hash<ExceptionInfo> ex) {
                # no thread can be started (a thread limit): the pool is not stopped; its queued tasks keep it alive
                # and run when a worker can be started, also after this controller was deleted, and a task that does
                # not run (the pool is deleted and cancels it, or the task's runner cannot call a deleted controller)
                # ends its dispatch without its request (see dispatchTaskRunner(), qore#7784)
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "stopping handler pool", ex);
            }
            # Only started handlers count. A queued callback can require this very worker to return first.
            peers.waitForZero();
            pool_stopped = True;  # Mark for recreation in start()
        } else {
            try {
                # Mark for recreation in start(); also when the stop of the pool in its own thread failed (it is
                # logged there), as the pool may not be used again; not when the pool could not be stopped at all
                # (see waitPoolStop()): it is kept, and used again by start()
                if (waitPoolStop(pool)) {
                    pool_stopped = True;
                }
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "stopping handler pool", ex);
            }
            # stopWait() runs every queued task (when no worker can be started, it waits and retries rather than
            # cancel a task), and every task ends its dispatch, on each of its exits, also when its body does not run
            # (qore#7769) or the task does not run at all (qore#7784, see Priv::HttpHandlerPool::cancelTask()).
            # The counts are not ended here, nor checked: a count that is left need not belong to this pool, or need
            # not have ended yet.  The queued tasks of a pool that was stopped from outside with ThreadPool::stop()
            # are canceled in the pool's thread, and end their counts there, before that stop() returns (the pool has
            # a task cancel callback; stopWait() then returns at once); a pool that outlived an earlier stop of the
            # controller (stopped in a task of its own, the thread that stops it could not be started) runs or
            # cancels its tasks later, on the listeners'
            # Counters, which the listeners keep across a restart; and a stop in a dispatch that runs in this thread
            # (an inline request, the preparation of a request) can run beside other dispatches on the other callback
            # dispatcher workers
        }
        # NOTE: We don't recreate the pool here anymore. The pool will be recreated
        # in start() if the controller is restarted. Recreating here would leave
        # a worker thread running that blocks process exit.
        if (detached_connections) {
            try {
                detached_connections = NOTHING;
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "destroying detached connections", ex);
            }
        }
        # the UDP sockets of the HTTP/3 listeners, closed below once no operation uses them
        *list<Socket> h3_sockets;
        if (detached_listeners) {
            foreach hash<HttpListenerInfo> linfo in (detached_listeners.iterator()) {
                # a socket that was deleted is no value (qore#7760), and needs no close (qore#8017)
                *Socket ls = linfo.listener;
                if (linfo.http_version == HttpVersionMode::H3 && ls) {
                    push h3_sockets, ls;
                }
            }
            try {
                detached_listeners = NOTHING;
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "destroying detached listeners", ex);
            }
        }
        # Second pass: cancel any operations that handler tasks managed to submit
        # before observing the stopping flag (narrow race window)
        {
            AutoWriteLock al(m_pin);
            if (connections) {
                conn_keys = keys connections;
                conn_sockets = ();
                foreach string uh in (conn_keys) {
                    hash<HttpActiveConnectionInfo> cinfo =
                        cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                    if (cinfo.state != HttpConnectionState::Http3
                            && cinfo.state != HttpConnectionState::Http3Sending) {
                        push conn_sockets, cinfo.sock;
                    }
                }
                race_connections = connections;
                connections = {};
            } else {
                conn_keys = NOTHING;
                conn_sockets = NOTHING;
            }
            in_flight_slots = {};
        }
        foreach string uh in (conn_keys) {
            try {
                controller.cancelByOwner(uh);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "cancelling late connection owner " + uh, ex);
            }
        }
        # an accept or read operation of a listener that a callback resubmitted after checking the stopping flag
        # before it was set; every callback that runs after the first flush sees the flag
        foreach string lhash in (listener_keys) {
            try {
                controller.cancelByOwner(lhash);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                    "cancelling late listener owner " + lhash, ex);
            }
        }
        foreach Socket sock in (conn_sockets) {
            try {
                controller.cancelAndClose(sock);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                    "cancelling and closing late connection socket " + get_object_unique_hash(sock), ex);
            }
        }
        reportSentResponses(race_connections);
        # test hook (a debug build of the library only): the last flush of the callbacks is about to be made
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("last-flush");
        }
        try {
            flushStoppedOwners(listener_keys, conn_keys);
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "flushing late cancellation callbacks", ex);
        }
        endSseStreams(race_connections);
        if (race_connections) {
            try {
                race_connections = NOTHING;
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "destroying late connections", ex);
            }
        }
        # the UDP socket of an HTTP/3 listener is closed here, as removeListener() does, now that no operation uses it
        # (an operation that holds the descriptor would only shut it down): otherwise it is closed only when its last
        # reference goes, an unknown time after stop() returns, and its port stays bound (qore#5812).  Its sessions
        # were ended when their operation was aborted above: each client was sent a QUIC CONNECTION_CLOSE
        # (SocketQuicServerPollOperation::abort()).  A TCP listener is closed by its HttpListener.
        foreach Socket sock in (h3_sockets) {
            try {
                sock.close();
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "closing an HTTP/3 listener socket", ex);
            }
        }
        # test hook (a debug build of the library only): the last flush of the callbacks has been made
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("ended");
        }
        return StopRan;
    }

    #! Stops the handler pool in a stop that does not run in a task of the pool, and waits for it (qore#8109)
    /** The pool is stopped with ThreadPool::stopWait(), which runs every queued task, in a thread of its own, which
        this stop waits for: a task of the pool that waits for this stop (it joins it, or the destructor of the
        server waits for it; see beginTaskStopWait()) ends only when this stop has ended, so it releases this wait,
        and this stop then waits only for the other tasks that run, as a stop in a task of the pool does.

        If no thread can be started (a thread limit), the pool is stopped in this thread, which waits for all of its
        tasks: a task that would wait for this stop from then on returns at once (see joinStop()).  If a task waits
        for this stop already, the pool cannot be stopped, as its stop would wait for that task: it is not stopped,
        and this stop waits only for the other tasks that run

        @param pool the handler pool

        @return @ref True if the pool is stopped (or stopping in its own thread), @ref False if it could not be
        stopped (no thread could be started for its stop, and a task waits for this stop)

        @throw THREADPOOL-ERROR the pool cannot be stopped
    */
    private:internal bool waitPoolStop(Priv::HttpHandlerPool pool) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        Priv::HttpPoolStopWait w();
        {
            AutoWriteLock al(m_pin);
            pool_stop_wait = w;
            if (stop_task_waiters) {
                w.release();
            }
        }
        on_exit defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            remove pool_stop_wait;
        });
        # True if no thread could be started for the stop of the pool
        bool no_thread;
        # test hook (a debug build of the library only)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("pool-thread");
        }
        try {
            # work of the module cleanup that stops the pool hands itself over to the thread that stops it (qore#7339);
            # the call is created by a static method, as this stop can run in the destructor, where a closure created
            # here would refer to the object being destroyed, which background refuses
            code<nothing()> stop_pool = AsyncIoController::wrapModuleCleanupWork(
                HttpAsyncSocketIoController::getPoolStopWait(pool, w, logger, log_callback));
            # test hook (a debug build of the library only): no thread can be started
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_fail_pool_stop_thread) {
                throw "THREAD-CREATION-FAILURE", "the thread that stops the handler pool is not started (test)";
            }
            background stop_pool();
        } catch (hash<ExceptionInfo> ex) {
            no_thread = True;
            HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                "starting the thread that stops the handler pool", ex);
        }
        # test hook (a debug build of the library only)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("pool-thread-tried");
        }
        if (no_thread) {
            # decided under the lock with which a task registers its wait (see beginTaskStopWait()): a task that
            # registered first released the wait; one that comes later finds the pool stopped in this thread, which
            # waits for it, and does not wait for this stop
            bool released;
            {
                AutoWriteLock al(m_pin);
                remove pool_stop_wait;
                released = w.released();
                if (!released) {
                    pool_wait_direct = True;
                }
            }
            if (!released) {
                on_exit defer_thread_cancel(sub () {
                    AutoWriteLock al(m_pin);
                    pool_wait_direct = False;
                });
                # test hook (a debug build of the library only)
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
                    callStopPhaseHook("pool-stop-direct");
                }
                pool.stopWait();
                return True;
            }
            # a task waits for this stop: the pool's stop would wait for it; the pool is kept
            logIntern(LoggerLevel::WARN, "Async HTTP shutdown: the handler pool is not stopped: no thread can be "
                "started for its stop, and a task of the pool waits for this stop");
            pool.active.waitForZero();
            return False;
        }
        # released by a task that waits for this stop: the other tasks that run are waited for
        if (w.wait()) {
            pool.active.waitForZero();
        }
        return True;
    }

    #! Waits for the callbacks of the operations and timers that a stop of the controller has canceled
    /** All callbacks of the host are waited for, but of those of sandboxed code only the ones of the given listeners and
        connections: the callback of a sandbox that has nothing to do with this controller can take any time, and must
        not hold up its stop

        @param listener_owners the owners of the operations of the listeners
        @param conn_owners the owners of the operations of the connections
    */
    private:internal flushStoppedOwners(*list<string> listener_owners, *list<string> conn_owners) {
        list<string> owners = listener_owners ?? cast<list<string>>(());
        foreach string owner in (conn_owners) {
            push owners, owner;
            push owners, HttpAsyncSocketIoController::getDelayedResponseOwner(owner);
        }
        controller.flushHostCallbacks(owners);
    }

    #! Cancels and closes the connections of a stopped controller (see stopIntern(), qore#8088)
    /** Called with no lock held; raises no exception

        @param conns the connections, removed from \c connections
    */
    private:internal cancelLeftConnections(hash<string, hash<HttpActiveConnectionInfo>> conns) {
        foreach hash<auto> i in (conns.pairIterator()) {
            try {
                controller.cancelByOwner(i.key);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                    "cancelling left connection owner " + i.key, ex);
            }
            hash<HttpActiveConnectionInfo> cinfo = cast<hash<HttpActiveConnectionInfo>>(i.value);
            # not the shared UDP socket of an HTTP/3 listener
            if (cinfo.state != HttpConnectionState::Http3 && cinfo.state != HttpConnectionState::Http3Sending) {
                try {
                    controller.cancelAndClose(cinfo.sock);
                } catch (hash<ExceptionInfo> ex) {
                    HttpAsyncSocketIoController::logShutdownExceptionOf(self,
                        "cancelling and closing left connection socket " + i.key, ex);
                }
            }
        }
        reportSentResponses(conns);
        # the completions of the cancelled operations have run when the stop returns
        try {
            flushStoppedOwners(NOTHING, keys conns);
        } catch (hash<ExceptionInfo> ex) {
            HttpAsyncSocketIoController::logShutdownExceptionOf(self, "flushing left cancellation callbacks", ex);
        }
        endSseStreams(conns);
    }

    #! Ends the streams of connections removed by a stop of the controller; see dispatchSseStreamEnd()
    private endSseStreams(*hash<string, hash<HttpActiveConnectionInfo>> conns) {
        foreach hash<auto> i in (conns.pairIterator()) {
            try {
                hash<HttpActiveConnectionInfo> cinfo = cast<hash<HttpActiveConnectionInfo>>(i.value);
                notifyH2StreamsEnded(cinfo.stream_op);
                endConnectionSseStream(i.key, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "ending SSE stream " + i.key, ex);
            }
        }
    }

    #! Returns True if the controller is running
    bool running() {
        return !has_been_stopped && controller.running();
    }

    #! Waits for all I/O threads to stop
    waitStop() {
        controller.waitStop();
    }

    #! Lazily initializes and returns the per-stream listener slot for an HTTP/2 stream
    private:internal Priv::StreamListenerSlot getH2StreamSlot(reference<*Priv::StreamListenerSlot> slot_ref,
            Http2PollOperation h2op, int stream_id) {
        if (slot_ref) {
            return slot_ref;
        }
        AutoLock al(stream_slot_init_lck);
        if (!slot_ref) {
            slot_ref = new Priv::StreamListenerSlot(
                sub (object listener) {
                    h2op.registerStreamListener(stream_id, listener);
                },
                sub () {
                    h2op.deregisterStreamListener(stream_id);
                });
        }
        return slot_ref;
    }

    #! Lazily initializes and returns the per-stream listener slot for an HTTP/3 stream
    private:internal Priv::StreamListenerSlot getH3StreamSlot(reference<*Priv::StreamListenerSlot> slot_ref,
            Http3ServerPollOperation h3op, int session_id, int stream_id) {
        if (slot_ref) {
            return slot_ref;
        }
        AutoLock al(stream_slot_init_lck);
        if (!slot_ref) {
            slot_ref = new Priv::StreamListenerSlot(
                sub (object listener) {
                    h3op.registerStreamListener(session_id, stream_id, listener);
                },
                sub () {
                    h3op.deregisterStreamListener(session_id, stream_id);
                });
        }
        return slot_ref;
    }

    #! Watches a multiplexed stream for peer close/reset or connection end
    /** Validates @a callback with check_thread_callable(), reserves the stream's exclusive listener slot
        (throwing @c HTTP-STREAM-LISTENER-ERROR without replacing any existing listener if already taken),
        and registers a one-shot watcher.  Returns an idempotent unwatch closure that releases the slot and
        suppresses any future callback invocation.  An exception that the callback raises is logged as a message
        about the request of @a log_context.
    */
    private code<nothing()> watchStreamClose(Priv::StreamListenerSlot slot, code<nothing()> callback,
            code<bool()> closed_check, auto log_context) {
        check_thread_callable(callback, "HttpAsyncSocketIoController::watch_stream_close()");
        int token = slot.reserve();
        Priv::StreamCloseWatcher watcher(remove callback, closed_check, slot, token,
            getStreamCloseWatchLogCall(log_context));
        slot.register(token, watcher);
        return sub () {
            watcher.unwatch();
        };
    }

    #! Returns the call that logs an exception raised by the callback of a stream close watch; see watchStreamClose()
    /** Created by a method of its own, so that it keeps no reference to the callback
    */
    private:internal code<nothing(hash<ExceptionInfo>)> getStreamCloseWatchLogCall(auto log_context) {
        return sub (hash<ExceptionInfo> ex) {
            logRequest(log_context, LoggerLevel::DEBUG, "stream close watch callback failed: %s",
                log_get_masked_exception_summary(ex));
        };
    }

    #! Watches the transmission of the response on an HTTP/2 or HTTP/3 stream
    /** Called on the request's handler thread before the response is submitted.  The callback is called exactly
        once, on a handler pool thread, with @ref True "True" once the response has been sent (HTTP/2: the frame
        with its \c END_STREAM flag has been written to the socket; HTTP/3: the stream has been closed after the
        peer acknowledged the complete response) or @ref False "False" if it was not.

        The callback is put behind a holder: the watch and the poll operation hold only the holder, and the callback
        is released in the handler-pool task that calls it (qore#7989).

        If the poll operation refuses the callback (see the exception below), it is not called: the caller gets the
        exception, and the response can be sent without the watch.  The same applies if the connection is closed and
        no thread can be started to call the callback: the exception is that of the thread that was not started.

        @param target the async target of the connection
        @param callback the callback for the result; the caller hands it over (<tt>remove</tt>)
        @param watch registers the watch with the stream's poll operation; returns @ref False "False" if the
        connection is closed

        @throw SANDBOX-REGISTRATION-ERROR a process-wide registration accepted the poll operation, which refuses the
        callback (see @ref sandbox_registered_objects)
        @throw PERMISSION-DENIED the poll operation refuses the code that \a watch gives it, as code that may not
        control threads created it (see @ref sandbox_thread_callables); \a callback itself may be the code of any
        %Program, as a thread of the handler pool calls it with the restrictions of its %Program
    */
    private watchMultiplexedResponseSend(HttpAsyncTarget target, code<nothing(bool)> callback,
            code<bool(code<nothing(bool)>)> watch, auto log_context) {
        Priv::HttpAfterSendHolder after_send(remove callback, log_context);
        bool watched;
        try {
            # the poll operation calls this on a controller worker, where no user code may run
            watched = watch(sub (bool sent) {
                dispatchResponseSendResult(target, after_send, sent);
            });
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-REGISTRATION-ERROR" || ex.err == "PERMISSION-DENIED") {
                # not a result of the transmission: the code that gave the callback has to know that it is not called
                # (qore#9746)
                rethrow;
            }
            logRequest(after_send.log_context, LoggerLevel::DEBUG,
                "cannot watch the transmission of a multiplexed response: %s",
                log_get_masked_exception_summary(ex));
        }
        if (!watched) {
            # this is the request's thread: its caller can report the result there if no other thread can be started
            dispatchResponseSendResult(target, after_send, False, True);
        }
    }

    #! Returns @ref True "True" if a connection's operation has sent its HTTP/1.x response completely
    /** @param cinfo the entry of the connection; its operation must have been canceled or be complete
    */
    private:internal static bool isResponseSent(hash<HttpActiveConnectionInfo> cinfo) {
        if (cinfo.state != HttpConnectionState::SendStreamResponse || !cinfo.stream_op) {
            return False;
        }
        string state = cinfo.stream_op.getState();
        return state == "sent" || state == "stream-complete";
    }

    #! Reports the HTTP/1.x responses of closed connections that were sent before the connections were closed
    /** Called after the entries of the connections have been removed and their operations canceled.  The completion of
        an operation that has sent its response can still wait for a thread then; it finds no entry, and reports
        nothing.  A response that was not sent is reported when its entry is released.

        @param conns the entries that have been removed, by the unique hashes of the connections
    */
    private:internal reportSentResponses(*hash<string, hash<HttpActiveConnectionInfo>> conns) {
        foreach hash<auto> i in (conns.pairIterator()) {
            try {
                hash<HttpActiveConnectionInfo> cinfo = cast<hash<HttpActiveConnectionInfo>>(i.value);
                if (cinfo.after_send && HttpAsyncSocketIoController::isResponseSent(cinfo)) {
                    dispatchResponseSendResult(cinfo.target, cinfo.after_send, True);
                }
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logShutdownExceptionOf(self, "reporting the response of " + i.key, ex);
            }
        }
    }

    #! Calls the after_send callback of a response with its transmission result on a handler pool thread
    /** User code must not run on the I/O thread or on a controller worker.  Only the first report of a holder's
        result calls its callback; the others do nothing.  The callback is taken from its holder by the handler-pool
        task that calls it, so that it is released there, inside the worker's active count, whatever else still holds
        the holder (qore#7989); when the handler pool does not take the task (it is stopping), it is called, and
        released, in a thread of its own; if that thread cannot be started either, it is not called, and an error is
        logged, or raised if \a raise_error is @ref True "True".

        @param target the async target of the connection
        @param after_send the holder of the callback
        @param sent the transmission result
        @param raise_error the caller handles the error of a callback that gets no thread
    */
    private:internal dispatchResponseSendResult(HttpAsyncTarget target, Priv::HttpAfterSendHolder after_send,
            bool sent, bool raise_error = False) {
        if (!after_send.claim()) {
            # the result was reported already
            return;
        }
        # work of the module cleanup that reports the result (the cancel of a connection whose response was being
        # sent) hands itself over to the thread that calls the callback (qore#7339); the call is created by a static
        # method, as this can run in the destructor (its cancel callbacks), where a closure created here would refer
        # to the object being destroyed, which background refuses
        *code<nothing()> c = AsyncIoController::wrapModuleCleanupWork(
            Priv::HttpAfterSendHolder::getCall(after_send, sent));
        # the call is handed over to the worker that runs it, and given back only if the submission fails, so that it
        # is released in the worker, not in this thread (qore#7986); the call takes the callback from its holder,
        # which is all that the callers (the connection's information and the watch of the response's transmission)
        # keep
        *code<nothing()> unsubmitted;
        try {
            submitToHandlerPoolOrGiveBack(target, remove c, \unsubmitted);
        } catch (hash<ExceptionInfo> ex) {
            # the handler pool no longer accepts tasks (the controller is stopping); the callback must still be
            # called exactly once
            logRequest(after_send.log_context, LoggerLevel::DEBUG,
                "cannot submit a response transmission result to the handler pool: %s",
                log_get_masked_exception_summary(ex));
            c = remove unsubmitted;
            if (!c) {
                # a task took the call: it runs there
                return;
            }
            # the callback runs in a closure of this module, as on the handler pool: a callable that restricted
            # code created is not scheduled onto another thread itself (qore#7056)
            try {
                background c();
            } catch (hash<ExceptionInfo> bg_ex) {
                if (raise_error) {
                    rethrow;
                }
                # the callers still have to handle the connection.  Nor is the callback called here: this can be an
                # I/O thread, or run with locks held
                logRequest(after_send.log_context, LoggerLevel::ERROR,
                    "cannot call the after_send callback: no thread can be started for it: %s",
                    log_get_masked_exception_summary(bg_ex));
            }
        }
    }

    #! Logs that a handler pool could not be stopped; static, so that the call that stops it refers to no controller
    /** @param stop_logger the logger, if any
        @param cbi the log callback with its level, if any (see setLogCallback())
        @param ex the error
    */
    private:internal static logPoolStopError(*LoggerInterface stop_logger, *hash<auto> cbi, hash<ExceptionInfo> ex) {
        # a logger or callback that fails is ignored, as in log() (qore#8731)
        try {
            if (!HttpAsyncSocketIoController::isLevelEnabled(LoggerLevel::ERROR, stop_logger, cbi)) {
                return;
            }
            string msg = sprintf("Async HTTP shutdown stopping handler pool failed: %s",
                log_get_masked_exception_summary(ex));
            if (cbi) {
                cbi.cb(LoggerLevel::ERROR, msg, NOTHING);
            } else {
                stop_logger.error("%s", msg);
            }
        } catch () {
        }
    }

    #! Returns a call that stops a handler pool and ends the given wait for it; static, so that it does not refer to
    #! an object (see waitPoolStop())
    private:internal static code<nothing()> getPoolStopWait(*Priv::HttpHandlerPool pool, *Priv::HttpPoolStopWait w,
            *LoggerInterface stop_logger, *hash<auto> cbi) {
        return sub () {
            on_exit {
                if (Option::HAVE_LIBRARY_DEBUGGING) {
                    *code<nothing()> hook = dbg_pool_stop_done_hook;
                    if (hook) {
                        try {
                            hook();
                        } catch (hash<ExceptionInfo> ex) {
                        }
                    }
                }
            }
            # Release the pool, logger, and wait object as waitPoolStop() is woken so stop() does not return while
            # this background thread still holds them and their hashes (qore#10250).  Each release has its own on_exit
            # block declared after w.setDone() (LIFO) so w.setDone() always runs even if stop_logger's or pool's
            # destructor throws.
            # in every case, or waitPoolStop() waits without end: also if this thread is canceled, or if the sandboxed
            # code that stops the controller, whose sandbox this thread and the wait object belong to, is interrupted
            # (qore#10329)
            on_exit defer_thread_cancel(sub () {
                (remove w).setDone();
            });
            on_exit {
                remove pool;
            }
            on_exit {
                remove stop_logger;
            }
            on_exit {
                remove cbi;
            }
            try {
                pool.stopWait();
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logPoolStopError(stop_logger, cbi, ex);
            }
        };
    }

    #! Returns a call that stops a handler pool; static, so that it does not refer to an object
    private:internal static code<nothing()> getPoolStop(Priv::HttpHandlerPool pool, *LoggerInterface stop_logger,
            *hash<auto> cbi) {
        return sub () {
            try {
                pool.stopWait();
            } catch (hash<ExceptionInfo> ex) {
                HttpAsyncSocketIoController::logPoolStopError(stop_logger, cbi, ex);
            }
        };
    }

    #! Submits a user-code body to the handler thread pool, wrapped in the target's
    #! per-dispatch context save/restore hooks
    /** All controller dispatches that may run user code (regular request handling,
        SSE disconnect notification, WebSocket close notification, WebSocket frame
        dispatch) MUST go through this method rather than calling
        @ref Qore::Thread::ThreadPool::submit() directly.  This guarantees that
        @ref HttpAsyncTarget::saveDispatchContext() runs immediately before the
        user-code body and that @ref HttpAsyncTarget::restoreDispatchContext()
        runs immediately after, on the same handler-pool thread, so that
        thread reuse cannot leak per-dispatch state from one callback into
        the next.

        The default \c saveDispatchContext()/\c restoreDispatchContext() are
        no-ops; subclasses such as the HttpServer integration override them to
        capture and restore framework-specific thread-local data.

        The task that runs \a body is submitted to the pool by this call, so
        \a body runs with the context (sandbox restrictions and provenance) of
        the code that calls it: the task takes the target/body pair from a
        handoff of this submission only, never the pair of another submission
        (qore#7494), and releases them before it ends; the closure that the
        pool keeps captures only the handoff.  The body is handed over to the
        task: this call keeps no reference to it, so its release (and the
        destructors that it runs) is in the worker, inside its active count,
        also when the worker ends before this call returns (qore#7792); a
        caller that keeps its own reference to \a body until the call returns
        releases it there instead: a caller that runs it elsewhere if the
        submission fails gets it back from submitToHandlerPoolOrGiveBack()
        (qore#7986).

        Exceptions raised by \a body are not caught here; callers may add their
        own try/catch inside \a body for dispatch-specific error handling.

        A task that runs after the controller was deleted (its pool outlived it: the controller was stopped in a task
        of its own pool, and the thread that stops the pool could not be started) does not run \a body: the body is
        released in the worker, inside its active count, without being called (qore#8088).  A task that the pool
        cancels (the pool is deleted, or stopped with @ref Qore::Thread::ThreadPool::stop() "ThreadPool::stop()",
        which the controller does not do: it stops its pool with
        @ref Qore::Thread::ThreadPool::stopWait() "ThreadPool::stopWait()", which runs the queued tasks) does not run
        \a body either.  Code that must run once is submitted with submitToHandlerPoolOrGiveBack() instead, whose
        code runs in both cases; the controller's own HTTP/2 and HTTP/3 requests then cancel their preparation and
        release their stream without running their handler, and the drainer of a WebSocket connection drops the
        connection's received frames and finishes the connection's operation if it has ended (qore#7011).

        The controller and the WebSocket operations submit their own work of these kinds with this method too: the
        kind is given to the first submission made in the calling thread during the call.  So an override of this
        method calls the base method once for the code that it is given (it can wrap it), before it submits anything
        else; other work that it submits first would take the kind, and the code would run as ordinary work.

        The controller submits the requests that it dispatches to the handler pool itself: an HTTP/1.1 request with
        a private submission of its own, which ends the request's dispatch if its target's saveDispatchContext()
        raises an exception (qore#7769), so a subclass that overrides this method does not see those requests; the
        HTTP/2 and HTTP/3 requests and other work are submitted with this method.

        @param target the async target whose dispatch hooks should wrap the call
        @param body the user-code closure to run on a handler-pool thread
        @throw PERMISSION-DENIED \a body, or the class of \a target, whose dispatch hooks run around it, was authored
        by code restricted from the \c THREAD_CONTROL domain (see
        @ref Qore::check_thread_callable() "check_thread_callable()")
        @throw any exception raised by ThreadPool::submit() (e.g. when stopping)
    */
    submitToHandlerPool(HttpAsyncTarget target, code<nothing()> body) {
        # the body runs on a thread of the handler pool: code that cannot start threads cannot have its code run there
        # (qore#7056)
        check_thread_callable(body, "HttpAsyncSocketIoController::submitToHandlerPool()");
        check_thread_callable(target, "HttpAsyncSocketIoController::submitToHandlerPool()");
        # work of the module cleanup that dispatches the body (a request of a server that such work started, the end of
        # a stream of a connection that the cleanup canceled) hands itself over to the handler pool's thread, so that
        # the cleanup waits until the body has run (qore#7339); code wrapped already is taken as it is
        body = AsyncIoController::wrapModuleCleanupWork(body);
        Priv::HttpHandlerPool pool = handler_pool;
        # the runner takes the work item of this submission only: a task of the pool runs with the context (sandbox
        # restrictions and provenance) of the code that submitted it, so the work item of another submission taken
        # from a shared queue could run with the wrong context (qore#7494); the body is handed over to it, so that the
        # worker drops its last reference inside its active count, not this thread when the worker ended first
        # (qore#7792); if the submission fails, the handoff releases it here without running it
        # the kind of the work (qore#7011): set by submitTaskOfKind() in this thread for code that must run once or
        # for a request of the controller, and taken by the first handoff made here; ordinary work otherwise
        Priv::HttpTaskHandoff handoff(target, remove body,
            (remove Priv::submitting_task_kind) ?? Priv::HttpHandlerTaskKind::Ordinary);
        # the handoff is the task's cancel data: the pool's task cancel callback ends the work item of a task that the
        # pool cancels as its kind says (qore#7011), and its task error callback ends that of a task whose target's
        # dispatch context could not be saved: it runs the body of one whose target was deleted (qore#8116), and ends
        # one whose target exists as its kind says (Priv::HttpHandlerPool::taskError(), qore#7011)
        submitHandlerTask(pool, handlerTaskRunner(pool, handoff), handoff);
    }

    #! Submits code of the given kind with submitToHandlerPool() (and so with an override of it), qore#7011
    /** The kind decides what a task does when it cannot run normally (its controller was deleted, or the pool
        canceled it, or the target's saveDispatchContext() raised an exception): see Priv::HttpHandlerTaskKind.  It
        is passed to the handoff of the submission in a thread-local variable, which the first handoff made in this
        thread takes, and which is cleared when this call returns.

        @param kind the kind of the work: never Priv::HttpHandlerTaskKind::Ordinary, which plain submitToHandlerPool()
        calls give
        @param target the async target whose dispatch hooks should wrap the call
        @param body the code; handed over (<tt>remove</tt>) by the caller

        @throw any exception raised by submitToHandlerPool()
    */
    private:internal submitTaskOfKind(Priv::HttpHandlerTaskKind kind, HttpAsyncTarget target, code<nothing()> body) {
        Priv::HttpHandlerHandoff::submitOfKind(self, kind, target, remove body);
    }

    #! Submits the processing of the messages of a WebSocket stream to the handler pool
    /** One of the two calls runs once: \a body, which runs user code, with the target's dispatch hooks around it, or
        \a abort, which runs none, if the task cannot run normally: this controller was deleted, the pool canceled the
        task, or the target's saveDispatchContext() raised an exception.

        @param target the async target whose dispatch hooks should wrap the call
        @param body processes the messages
        @param abort ends the stream without its messages
        @param sock the socket of the connection (HTTP/2) or of the listener (HTTP/3); the call counts among the
        handler threads of the connection, but does not wait for one (see @ref httpserverasyncio_connection_threads)
        @param listener the listener of the connection
        @param quic_session_id the connection's session ID (HTTP/3)

        @throw PERMISSION-DENIED see submitToHandlerPool()
        @throw any exception raised by submitToHandlerPool() (e.g. when stopping); neither call runs then.  If an
        override of it raises an exception after a task took the call, this method returns normally

        @since HttpServerAsyncIo 1.22
    */
    submitStreamMessages(HttpAsyncTarget target, code<nothing()> body, code<nothing()> abort, *Socket sock,
            *HttpServer::HttpListenerInterface listener, *int quic_session_id) {
        # checked here, as the closure submitted for them is code of this module (qore#7056)
        check_thread_callable(body, "HttpAsyncSocketIoController::submitStreamMessages()");
        check_thread_callable(abort, "HttpAsyncSocketIoController::submitStreamMessages()");
        submitStreamCall(target, body, abort, sock, listener, quic_session_id, True);
    }

    #! Submits a call for a stream to the handler pool; see submitStreamMessages()
    /** @param messages True for the messages of a WebSocket, which get a place in any case; another call needs a free
        one

        @return False if the call would need a place of the connection and none is free: neither call runs then
    */
    private:internal bool submitStreamCall(HttpAsyncTarget target, code<nothing()> body, code<nothing()> abort,
            *Socket sock, *HttpServer::HttpListenerInterface listener, *int quic_session_id, bool messages) {
        *Priv::HttpRequestPlace place;
        # the place is lost otherwise if this thread is canceled or the pool takes no work
        on_error if (place) {
            place.release();
        }
        if (sock && (int max = getMaxConnectionHandlerThreads(listener))) {
            string conn = get_object_unique_hash(sock);
            if (exists quic_session_id) {
                conn += ":quic:" + quic_session_id;
            }
            # not the place that one request gets if only messages have the others (see take())
            place = messages ? places.takeForMessages(conn, max, sock) : places.take(conn, max, sock, True);
            if (!place) {
                return False;
            }
        }
        # taken once: by the task or, if the submission fails, here
        Priv::HttpHandlerWorkItem item(sub () {
            on_exit if (place) {
                place.release();
            }
            if (Priv::aborting_task) {
                abort();
            } else {
                body();
            }
        });
        try {
            submitTaskOfKind(Priv::HttpHandlerTaskKind::SelfEnding, target,
                Priv::HttpHandlerWorkItem::getRunner(item));
        } catch () {
            if (item.take()) {
                rethrow;
            }
        }
        return True;
    }

    #! Submits code to the handler pool with submitToHandlerPool() and hands it over; gives it back if it fails
    /** For a caller that runs the code elsewhere when the handler pool does not take it (it is stopping), and that
        must therefore get it back: the code is handed over to the task that runs it, so this call and its caller keep
        no reference to it, and its release (and the destructors that it runs) is in the worker, inside its active
        count, also when the worker ends before this call returns (qore#7986).  When the submission raises an
        exception, \a unsubmitted is set to the code, which has not run, and the exception is raised again; the caller
        then runs it, once, or releases it.  The code is given back to this call or taken by a task, never both: if
        no code is given back (only possible with an override of submitToHandlerPool() that raises an exception after
        its submission), a task took the code, which runs there.

        The caller passes the code with <tt>remove</tt> (ex: <tt>submitToHandlerPoolOrGiveBack(target, remove c,
        \\unsubmitted)</tt>), so that it keeps no reference of its own.  The code is submitted with
        submitToHandlerPool(), and so with an override of it, as a closure of this module that runs it.

        The code is code that must run once (the result of a response's transmission, the end of a stream, the end of
        a WebSocket connection, which releases its handler thread: not the connection's
        @ref HttpServerAsyncIo::HttpAsyncTarget::onWebSocketClose() "onWebSocketClose()" callback, which is ordinary
        work): unlike the code of submitToHandlerPool(), it also runs when its task cannot call
        the controller, which was deleted, and when the pool cancels its task, without the controller (qore#7011), and
        when the target's saveDispatchContext() raises an exception, without the dispatch context (the exception is
        raised then when the code has run).

        @param target the async target whose dispatch hooks should wrap the call
        @param body the user-code closure to run on a handler-pool thread
        @param unsubmitted set to \a body when this call raises an exception, unless a task took it; not changed
        otherwise

        @throw PERMISSION-DENIED \a body, or the class of \a target, whose dispatch hooks run around it, was authored
        by code restricted from the \c THREAD_CONTROL domain (see
        @ref Qore::check_thread_callable() "check_thread_callable()")
        @throw any exception raised by submitToHandlerPool() (e.g. when stopping)

        @since HttpServerAsyncIo 1.0
    */
    submitToHandlerPoolOrGiveBack(HttpAsyncTarget target, code<nothing()> body,
            reference<*code<nothing()>> unsubmitted) {
        *Priv::HttpHandlerWorkItem item;
        try {
            # the code is checked here, as the closure submitted for it is code of this module (qore#7056)
            check_thread_callable(body, "HttpAsyncSocketIoController::submitToHandlerPoolOrGiveBack()");
            item = new Priv::HttpHandlerWorkItem(remove body);
            # code that must run once (qore#7011)
            submitTaskOfKind(Priv::HttpHandlerTaskKind::Terminal, target, Priv::HttpHandlerWorkItem::getRunner(item));
        } catch () {
            # the code that no task took is given back; one that a task took runs there
            unsubmitted = exists body ? remove body : (item ? item.take() : NOTHING);
            rethrow;
        }
    }

    #! Submits the work item of an HTTP/1.1 dispatch to the handler pool; see submitToHandlerPool()
    /** The task's runner ends the dispatch if the target's saveDispatchContext() raises an exception, so that the body,
        which ends it otherwise, does not run (see runDispatchBody(), qore#7769), and if it cannot call the controller,
        which was deleted (the pool outlived it, qore#7784); its success path is that of submitToHandlerPool().  A
        task that the pool cancels ends the dispatch in the pool's callback for its canceled tasks (see
        Priv::HttpHandlerPool::cancelTask(), qore#7784), and one whose runner the pool's worker never called in the
        pool's callback for the errors of its tasks (see Priv::HttpHandlerPool::taskError())

        @throw any exception raised by ThreadPool::submit(); the dispatch is then the caller's to end
    */
    private submitDispatchToHandlerPool(HttpAsyncTarget target, code<nothing()> body,
            *Priv::HttpWaitingRequest waiting) {
        check_thread_callable(body, "HttpAsyncSocketIoController::submitToHandlerPool()");
        check_thread_callable(target, "HttpAsyncSocketIoController::submitToHandlerPool()");
        body = AsyncIoController::wrapModuleCleanupWork(body);
        Priv::HttpHandlerPool pool = handler_pool;
        # the body is handed over, as in submitToHandlerPool() (qore#7792)
        Priv::HttpHandlerHandoff handoff(target, remove body);
        if (waiting) {
            handoff.waiting = waiting;
        }
        # the handoff is the task's cancel data, with which the pool's task cancel callback ends the dispatch of a task
        # that the pool cancels (qore#7784)
        submitHandlerTask(pool, dispatchTaskRunner(pool, handoff), handoff);
    }

    #! Submits a task that runs a work item of submitToHandlerPool() to the handler pool
    /** The task runs with the context (sandbox restrictions and provenance) of the code that submits it: the code
        that called submitToHandlerPool(), and an override of this method on the call stack.  An override must submit
        the task by calling this method of HttpAsyncSocketIoController in the calling thread; it should hand it over
        (<tt>remove task</tt>), so that the worker releases it (qore#7792), unless it keeps the task on purpose.

        This is a test hook, not an extension point: a test holds a submission here, after its task was submitted, to
        make submissions overlap at a point of its choice (qore#7494).

        @param pool the handler pool
        @param task the task to submit
        @param cancel_data the task's handoff, that of an HTTP/1.1 dispatch or of a task of submitToHandlerPool(): the
        pool's task cancel callback gets it if the pool cancels the task (see Priv::HttpHandlerPool::cancelTask()),
        and its task error callback if the task raises an exception (see Priv::HttpHandlerPool::taskError())

        @throw any exception raised by ThreadPool::submit() (e.g. when stopping)
    */
    private submitHandlerTask(Qore::Thread::ThreadPool pool, code task, *object cancel_data) {
        # the task is handed over to the pool, so that the worker releases it, not this thread (qore#7792)
        pool.submit(remove task, NOTHING, cancel_data);
    }

    #! Takes the handler-pool thread that runs the calling task out of the handler pool
    /** For a task that keeps its thread for the life of a connection, as a persistent HTTP/1.x handler session does
        (it keeps thread-bound resources such as a database transaction across the requests of the connection), so
        that it does not count against \c max_handler_threads and other requests are still served; see
        @ref Qore::Thread::ThreadPool::detachCurrentThread() "ThreadPool::detachCurrentThread()".  The thread ends when
        its task returns, and stop() waits for it.

        @return @ref True if the calling thread is a thread of the handler pool and is now detached from it (or
        already was), @ref False if it is not, or if the pool is stopping

        @since HttpServerAsyncIo 1.0
    */
    bool detachHandlerThread() {
        *ThreadPool pool = handler_pool;
        if (!pool) {
            return False;
        }
        try {
            return pool.detachCurrentThread();
        } catch (hash<ExceptionInfo> ex) {
            # the pool was deleted after the test
            if (ex.err != "OBJECT-ALREADY-DELETED") {
                rethrow;
            }
        }
        return False;
    }

    #! Returns the calls that lend the HTTP/1.1 dispatch of a thread to another thread (qore#7011)
    /** They are given only to the creator of a controller (the \c internal_calls_receiver option of the constructor,
        which the HTTP server gives), never to code that has a controller or a server: a loan that is not given back
        would leave a dispatch counted, so that a drain of the controller waits for it.  The calls are bound to this
        controller: each refuses (raising \c HTTP-DISPATCH-LOAN-ERROR and changing nothing) to lend a dispatch that this
        controller does not count, or to act on a loan that another controller made, so that the calls of a controller
        that any code can create never touch the counts of another controller.  See lendDispatch()
    */
    private:internal hash<auto> getDispatchLoanCalls() {
        return {
            "lend": \self.lendDispatch(),
            "borrow": \self.borrowDispatch(),
            "end_borrow": \self.endBorrowedDispatch(),
            "give_back": \self.returnDispatch(),
            "register_conn_limit": \self.registerListenerConnectionLimit(),
            "unregister_conn_limit": \self.unregisterListenerConnectionLimit(),
        };
    }

    #! Returns @ref True "True" if the given Counter counts the HTTP/1.1 dispatches of this controller (qore#7011)
    private:internal bool countsDispatches(Counter c) {
        if (c === dispatch_count) {
            return True;
        }
        AutoReadLock al(m);
        foreach HttpListenerDrainState lds in (listener_states.iterator()) {
            if (lds.dispatch_count === c) {
                return True;
            }
        }
        return False;
    }

    #! Returns the given loan if this controller made it (qore#7011)
    /** @throw HTTP-DISPATCH-LOAN-ERROR the object is not a loan of this controller
    */
    private:internal Priv::HttpDispatchLoan ownLoan(object loan) {
        if (!(loan instanceof Priv::HttpDispatchLoan) || cast<Priv::HttpDispatchLoan>(loan).owner !== self) {
            throw "HTTP-DISPATCH-LOAN-ERROR", "the loan was not made by this controller";
        }
        return cast<Priv::HttpDispatchLoan>(loan);
    }

    #! Lends the HTTP/1.1 dispatch that the calling thread runs to another thread that runs its work (qore#7011)
    /** For a thread that waits while another thread runs a request for it (the thread of a persistent HTTP/1.x session
        whose connection has a request for another handler): the dispatch that the calling thread runs, which a drain
        in the other thread then ends as its own (see waitDrain(), waitListenerDrain()), the calling thread's share of
        the active tasks of the handler pool, which it does not hold while it only waits, so that a stop of the pool in
        the other thread does not wait for it, and the pool that the calling thread works for, whose worker the other
        thread is for the loan.  The other thread takes the loan with borrowDispatch() and gives it back with
        endBorrowedDispatch(); the calling thread then takes back what is left of it with returnDispatch(), on every
        path

        @return the loan

        @throw HTTP-DISPATCH-LOAN-ERROR the calling thread runs no dispatch of this controller, or its share of the
        active tasks of a handler pool is not that of its pool; nothing is changed
    */
    private:internal object lendDispatch() {
        *Counter dispatch = Priv::running_dispatch;
        if (!dispatch || !countsDispatches(dispatch)) {
            throw "HTTP-DISPATCH-LOAN-ERROR", "the calling thread runs no HTTP/1.1 dispatch of this controller";
        }
        *Counter pool_count = Priv::handler_task_count;
        *ThreadPool pool = Priv::running_handler_pool;
        if (pool_count && (!(pool instanceof Priv::HttpHandlerPool)
                || cast<Priv::HttpHandlerPool>(pool).active !== pool_count)) {
            throw "HTTP-DISPATCH-LOAN-ERROR", "the share of the calling thread is not that of its handler pool";
        }
        Priv::HttpDispatchLoan loan();
        loan.owner = self;
        loan.dispatch = dispatch;
        Priv::running_dispatch = NOTHING;
        # the pool is recorded in every loan, so that the loan is given back to the pool that it came from
        loan.pool = pool;
        if (pool_count) {
            Priv::handler_task_count = NOTHING;
            loan.pool_count = pool_count;
            pool_count.dec();
        }
        return loan;
    }

    #! Takes a loan of lendDispatch() in the thread that runs the work of the lending thread (qore#7011)
    /** The dispatch of the loan is the one that this thread runs until endBorrowedDispatch(), and this thread runs it
        as a worker of the lending thread's handler pool: a stop of the controller in this thread stops the pool in a
        thread of its own and waits for the pool's other workers, as in a worker of the pool (the lending thread gave
        up its share)

        @throw HTTP-DISPATCH-LOAN-ERROR the loan was not made by this controller, or is taken already; nothing is
        changed
    */
    private:internal borrowDispatch(object loan) {
        Priv::HttpDispatchLoan l = ownLoan(loan);
        if (l.borrowed) {
            throw "HTTP-DISPATCH-LOAN-ERROR", "the loan is taken already";
        }
        l.borrowed = True;
        l.borrower_dispatch = Priv::running_dispatch;
        Priv::running_dispatch = l.dispatch;
        l.borrower_pool = Priv::running_handler_pool;
        if (l.pool) {
            Priv::running_handler_pool = l.pool;
        }
    }

    #! Gives back a loan of lendDispatch() in the thread that took it with borrowDispatch() (qore#7011)
    /** A dispatch that a drain in this thread ended is not given back

        @throw HTTP-DISPATCH-LOAN-ERROR the loan was not made by this controller, or is not taken; nothing is changed
    */
    private:internal endBorrowedDispatch(object loan) {
        Priv::HttpDispatchLoan l = ownLoan(loan);
        if (!l.borrowed) {
            throw "HTTP-DISPATCH-LOAN-ERROR", "the loan is not taken";
        }
        l.borrowed = False;
        if (Priv::running_dispatch !== l.dispatch) {
            remove l.dispatch;
        }
        Priv::running_dispatch = remove l.borrower_dispatch;
        Priv::running_handler_pool = remove l.borrower_pool;
    }

    #! Takes back a loan of lendDispatch() in the thread that lent it (qore#7011)
    /** The calling thread runs the dispatch of the loan again (unless a drain in the borrowing thread ended it), works
        for its pool again, and has its share of the active tasks of the handler pool again; a loan is given back once

        @throw HTTP-DISPATCH-LOAN-ERROR the loan was not made by this controller, is still taken, or was given back
        already; nothing is changed
    */
    private:internal returnDispatch(object loan) {
        Priv::HttpDispatchLoan l = ownLoan(loan);
        if (l.borrowed || l.returned) {
            throw "HTTP-DISPATCH-LOAN-ERROR", l.borrowed
                ? "the loan is still taken"
                : "the loan was given back already";
        }
        l.returned = True;
        Priv::running_dispatch = remove l.dispatch;
        Priv::running_handler_pool = remove l.pool;
        *Counter pool_count = remove l.pool_count;
        if (pool_count) {
            pool_count.inc();
            Priv::handler_task_count = pool_count;
        }
    }

    #! Binds the worker to this generation of the pool and to the handoff of its own submission (qore#7494). The
    #! submitted closure captures the handoff, not the request and body: the worker takes them out of it, so that they
    #! are released when the worker's task ends, not with the closure.
    /** A run that raises an exception before it reached runHandlerPoolTask() (it could not call the controller, which
        was deleted: the pool outlived it) ends the work item without the controller
        (Priv::HttpTaskHandoff::runAborted(), qore#7011), as its kind says: ordinary work is dropped (qore#8088), code
        that must run once runs, and the body of an HTTP/2 or HTTP/3 request cancels the request's preparation and
        releases its stream without running its handler; the \c OBJECT-ALREADY-DELETED exception of such a run is not
        raised as an unhandled exception of the pool's thread.  A run that reached runHandlerPoolTask() leaves a work
        item that it did not take in the handoff (its target's saveDispatchContext() raised an exception, see
        runHandlerBody()), which is the task's cancel data: the pool's task error callback ends it
        (Priv::HttpTaskHandoff::runForTaskError()): the body of a work item whose target was deleted runs, so that its
        request is refused (qore#8116), and a work item whose target exists is ended as its kind says, without the
        dispatch context (qore#7011).  Any other exception, and one raised after the run took the work item, is raised
        again.
    */
    private code<nothing()> handlerTaskRunner(Priv::HttpHandlerPool pool, Priv::HttpTaskHandoff handoff) {
        return sub () {
            try {
                runHandlerPoolTask(pool, handoff);
            } catch (hash<ExceptionInfo> ex) {
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_handler_task_error_hook) {
                    try {
                        dbg_handler_task_error_hook(ex.err);
                    } catch () {
                    }
                }
                # a run that reached runHandlerPoolTask() (which installs the pool identity) leaves a work item that
                # it did not take to the pool's task error callback
                if (!Priv::running_handler_pool && handoff.runAborted(pool) && ex.err == "OBJECT-ALREADY-DELETED") {
                    # the controller was deleted before the run could take the work item, which ran without it
                    return;
                }
                rethrow;
            }
        };
    }

    #! Ends an HTTP/2 or HTTP/3 request whose task cannot run it (qore#7011)
    /** Called by the body of the request's task when it runs only to end the request (Priv::aborting_task): its
        controller was deleted before the task could call it, the pool canceled the task (see
        Priv::HttpTaskHandoff::runAborted()), or the target's dispatch context could not be saved (see
        Priv::HttpTaskHandoff::runWithoutContext(), also with a controller).  The request's handler does not run;
        the target's preparation of the request is canceled, and the connection of an HTTP/2 request is closed, with
        its other streams: no controller serves it any more, or, for a failed save, the connection's requests run with
        a context that the target cannot give, as an HTTP/1.1 connection is closed when its dispatch context cannot be
        saved (qore#7769).  That of an HTTP/3 request is the listener's socket, which all its sessions share, and stays
        open; the request's stream is reset (refuseHttp3Stream()).  The body's cleanup block releases the stream.
        Static: it refers to no controller.

        @param target the request's target; a target that was deleted is no value for its class type (qore#7760): it
        has no preparation to cancel, and the connection of an HTTP/2 request is closed all the same (qore#8600)
        @param info the information that the target was given in its preparation of the request
        @param sock the connection of an HTTP/2 request

        @throw any exception of the target's
        @ref HttpServerAsyncIo::HttpAsyncTarget::cancelPreparedHttpRequest() "cancelPreparedHttpRequest()"; the
        connection is closed then too
    */
    private:internal static abortMultiplexedRequest(*HttpAsyncTarget target, hash<HttpConnectionInfo> info,
            *Socket sock) {
        on_exit {
            if (sock) {
                try {
                    sock.close();
                } catch () {
                    # closed already
                }
            }
        }
        # a deleted target has no preparation to cancel (see Priv::HttpTaskHandoff::callTarget())
        Priv::HttpTaskHandoff::callTarget(target, sub () { target.cancelPreparedHttpRequest(info); });
    }

    #! Resets the stream of an HTTP/3 request whose task cannot run it: the client can send the request again
    /** With \c H3_REQUEST_REJECTED (Http3ServerPollOperation::refuseStream()), which also wakes the I/O thread.  Raises
        no exception, also in a canceled thread; does nothing if the connection has ended.  Static: it refers to no
        controller, which can have been deleted.

        @param cinfo the connection entry of the request
        @param session_id the request's QUIC session
        @param stream_id the request's stream
    */
    private:internal static refuseHttp3Stream(hash<HttpActiveConnectionInfo> cinfo, int session_id, int stream_id) {
        defer_thread_cancel(sub () {
            try {
                cast<Http3ServerPollOperation>(cinfo.stream_op).refuseStream(session_id, stream_id);
            } catch () {
                # the connection is closed
            }
        });
    }

    #! The runner of the task of an HTTP/1.1 dispatch (see submitDispatchToHandlerPool())
    /** A run that raises an exception before it took the work item (it could not call the controller, which was
        deleted: the pool outlived it) ends the dispatch without its request (Priv::HttpHandlerHandoff::abortDispatch(),
        qore#7784); a run that took it ended its dispatch, and the abort finds no work item.  A task that the pool
        cancels ends its dispatch in the pool's task cancel callback, which gets the task's handoff as its cancel data
        (Priv::HttpHandlerPool::cancelTask())

        The \c OBJECT-ALREADY-DELETED exception of a run that could not call the deleted controller is the expected end
        of such a task, whose dispatch the abort ended: it is not raised as an unhandled exception of the pool's
        thread.  Any other exception, and one raised after the run took the work item, is raised again.
    */
    private code<nothing()> dispatchTaskRunner(Priv::HttpHandlerPool pool, Priv::HttpHandlerHandoff handoff) {
        return sub () {
            try {
                runDispatchPoolTask(pool, handoff);
            } catch (hash<ExceptionInfo> ex) {
                if (handoff.abortDispatch() && ex.err == "OBJECT-ALREADY-DELETED") {
                    # the controller was deleted before the run could take the work item; the abort ended the dispatch
                    return;
                }
                rethrow;
            }
        };
    }

    #! Runs the task of an HTTP/1.1 dispatch: runHandlerPoolTask() with runDispatchBody()
    /** Keep in step with runHandlerPoolTask(): the pool identity stays installed so that a stop in a destructor that
        the release of the submitted callable runs is recognized (qore#6253), and the worker counts as active until
        its body and work item are released (qore#7494)
    */
    private runDispatchPoolTask(Priv::HttpHandlerPool pool, Priv::HttpHandlerHandoff handoff) {
        Priv::running_handler_pool = pool;
        Counter count = pool.active;
        count.inc();
        Priv::handler_task_count = count;
        on_exit {
            if (Priv::handler_task_count) {
                Priv::handler_task_count = NOTHING;
                count.dec();
            }
        }
        runDispatchBody(handoff);
    }

    #! Runs the body of an HTTP/1.1 dispatch: runHandlerBody(), and if the target's saveDispatchContext() raises an
    #! exception, the body is called with Priv::aborting_dispatch set, so that it ends its dispatch without the
    #! request: a later stop of the request's listener does not wait for it (qore#7769)
    /** Keep in step with runHandlerBody(): the worker takes the work item of its own submission only (qore#7494), and
        the body, target and dispatch context are released before the worker drops its active count
    */
    private runDispatchBody(Priv::HttpHandlerHandoff handoff) {
        *hash<auto> task = handoff.take();

        *HttpAsyncTarget target = task.target;
        *code<nothing()> body = task.body;
        # the handoff is created with both, and only this runner takes them (or the submission, for a task that was
        # not queued); a target that was deleted (qore#7996) is no value here
        if (!exists target || !exists body) {
            endIncompleteDispatchTask(task);
            return;
        }

        auto save;
        try {
            save = target.saveDispatchContext();
        } catch (hash<ExceptionInfo> ex) {
            # the target can have deleted the controller (qore#8005), whose methods cannot be called then: the
            # static method ends the dispatch without it, also if the call of the method fails because another thread
            # deleted it after the test (the method raises no exception of its own).  The method is called while the
            # controller exists, as passing self to the static method here made the assignment of the body local
            # above cost every task about 1k instructions more (callgrind)
            if (self) {
                try {
                    endAbortedDispatchBody(body, ex);
                } catch () {
                    HttpAsyncSocketIoController::endAbortedDispatchBodyOf(NOTHING, body, ex);
                }
            } else {
                HttpAsyncSocketIoController::endAbortedDispatchBodyOf(NOTHING, body, ex);
            }
            # a target that was deleted (no value) is no error of the task: its request was refused (qore#8091)
            if (target) {
                rethrow;
            }
            return;
        }
        on_exit {
            Priv::running_dispatch = NOTHING;
            # a target that the request deleted (qore#7996) or another thread deletes has no context to restore (see
            # Priv::HttpTaskHandoff::restoreContext())
            Priv::HttpTaskHandoff::restoreContext(target, save);
        }
        body();
    }

    #! Ends an HTTP/1.1 dispatch task that has no target (it was deleted, qore#7996) or no body (see runDispatchBody())
    /** The error is logged, and the body that ends the dispatch is called, if there is one, also if the log raises an
        exception; without its body the dispatch cannot be ended here, as only the body has its Counter.  A method of
        its own, so that runDispatchBody() has no code for this case, which every one of its exits would pay for

        @param task the task, with its target in \c target and its body in \c body, if it has them
    */
    private:internal endIncompleteDispatchTask(*hash<auto> task) {
        *HttpAsyncTarget target = task.target;
        *code<nothing()> body = task.body;
        # a task whose target was deleted after its submission ends its dispatch with the refusal of its request,
        # which is logged then (qore#8091)
        if (!exists body || exists target) {
            logIntern(LoggerLevel::ERROR, "HTTP/1.1 dispatch task without its %s: the request is not handled",
                exists target ? "body" : "target and body");
        }
        if (exists body) {
            HttpAsyncSocketIoController::endAbortedDispatchBodyOf(self, body, NOTHING);
        }
    }

    #! Calls the body of an HTTP/1.1 dispatch that cannot run, so that it ends its dispatch (see
    #! endAbortedDispatchBodyOf()); its code raises no exception, but its call on a controller that was deleted raises
    #! OBJECT-ALREADY-DELETED, on which the caller calls endAbortedDispatchBodyOf() itself
    private:internal endAbortedDispatchBody(code<nothing()> body, *hash<ExceptionInfo> ex) {
        HttpAsyncSocketIoController::endAbortedDispatchBodyOf(self, body, ex);
    }

    #! Calls the body of an HTTP/1.1 dispatch that cannot run, so that it ends its dispatch (qore#7769)
    /** The body ends the dispatch with endAbortedDispatchOf(), whose steps do not depend on each other; an exception
        that it raises nevertheless is logged here, as the error of the task is the one that is raised.  Static, as the
        target's saveDispatchContext() can delete the controller (qore#8005): a deleted controller is no value for its
        class type, and the body still ends the dispatch, with no log
    */
    private:internal static endAbortedDispatchBodyOf(*HttpAsyncSocketIoController ctrl, code<nothing()> body,
            *hash<ExceptionInfo> ex) {
        Priv::aborting_dispatch = ex ?? <ExceptionInfo>{"err": "HTTP-DISPATCH-ERROR",
            "desc": "the handler-pool task has no target"};
        on_exit Priv::aborting_dispatch = NOTHING;
        try {
            body();
        } catch (hash<ExceptionInfo> body_ex) {
            try {
                if (ctrl) {
                    ctrl.logIntern(LoggerLevel::ERROR, "Error ending an HTTP/1.1 dispatch that cannot run: %s: %s",
                        get_ex_pos(body_ex), log_get_masked_exception_summary(body_ex));
                }
            } catch () {
            }
        }
    }

    #! Runs a task of submitToHandlerPool(); runDispatchPoolTask() is its variant for HTTP/1.1 dispatches (keep in step)
    private runHandlerPoolTask(Priv::HttpHandlerPool pool, Priv::HttpTaskHandoff handoff) {
        # ThreadPool clears thread-local variables after releasing the submitted callable. Leaving the pool
        # identity installed also recognizes a stop in a destructor run by that release.
        Priv::running_handler_pool = pool;
        Counter count = pool.active;
        count.inc();
        Priv::handler_task_count = count;
        on_exit {
            if (Priv::handler_task_count) {
                Priv::handler_task_count = NOTHING;
                count.dec();
            }
        }
        # a run whose save of the target's dispatch context raised an exception leaves its work item in the handoff,
        # which the pool's task error callback ends (Priv::HttpTaskHandoff::runForTaskError()): the worker's active
        # count is handed over to it, so that the task counts as active until its work item has ended, and a wait for
        # the pool's tasks (a stop) cannot return before (qore#8600); only on an exception, which the callback always
        # gets: a task that runs costs nothing more
        on_error {
            if (handoff.task && Priv::handler_task_count) {
                handoff.kept_count = remove Priv::handler_task_count;
            }
        }
        runHandlerBody(handoff);
    }

    #! The body, target and dispatch context are released before this worker drops its active count; runDispatchBody()
    #! is its variant for HTTP/1.1 dispatches (keep in step).
    private runHandlerBody(Priv::HttpTaskHandoff handoff) {
        # the work item of this worker's own submission (qore#7494): it is taken once the target's dispatch context has
        # been saved, so that a save that raises an exception leaves it in the handoff, which is the task's cancel
        # data, with no cost for a task that runs: the pool's task error callback then runs the body of a target that
        # was deleted after the test below (by another thread), as runIncompleteHandlerTask() would (qore#8116), and
        # ends the work item of a target that exists as its kind says, without the dispatch context (qore#7011; see
        # Priv::HttpHandlerPool::taskError())
        *HttpAsyncTarget target = handoff.task.target;
        if (!exists target) {
            runIncompleteHandlerTask(handoff.take().body);
            return;
        }

        auto save = target.saveDispatchContext();
        # the handoff is created with its body, and only this runner takes it
        *code<nothing()> body = handoff.take().body;
        on_exit {
            Priv::running_dispatch = NOTHING;
            # a target that the request deleted (qore#7996) or another thread deletes has no context to restore (see
            # Priv::HttpTaskHandoff::restoreContext())
            Priv::HttpTaskHandoff::restoreContext(target, save);
        }
        body();
    }

    #! Runs a task of submitToHandlerPool() whose target was deleted (qore#8091), or logs a task without its body
    /** A target that was deleted after the task was submitted (by another thread, or by its own code) is no value for
        its class type (qore#7760): the body runs without the target's dispatch context, so that the body of a request
        answers its request with the refusal of a deleted target (503, Service Unavailable), and other work (the
        result of a response's transmission, the end of a stream, the release of an operation) runs exactly once, as
        it must; a call of the deleted target in the body raises an exception, which the body handles.  A method of
        its own, so that runHandlerBody() has no code for this case, which every one of its exits would pay for

        @param body the task's body, if it has one
    */
    private:internal runIncompleteHandlerTask(*code<nothing()> body) {
        # keep in step with Priv::HttpTaskHandoff::runForTaskError()
        if (!exists body) {
            logIntern(LoggerLevel::ERROR, "handler-pool task without its body: nothing is run");
            return;
        }
        on_exit Priv::running_dispatch = NOTHING;
        body();
    }

    #! Reserves a new HTTP/1 session attempt before dispatching to its handler
    string reservePersistentSessionAttempt(string key, object owner) {
        string attempt = get_random_bytes(16).toHex();
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        session_attempts{attempt} = {"key": key, "owner": owner};
        pending_attempts_by_key{key} = attempt;
        return attempt;
    }

    #! Requests owner-thread cleanup and returns its completion counter, including during initial dispatch
    *Counter closePersistentSessionAttempt(string attempt, object owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        if (!session_attempts{attempt} || session_attempts{attempt}.owner !== owner) {
            return NOTHING;
        }
        return closeAttemptIntern(attempt);
    }

    #! Called under persistent_queue_mutex; a second close waits for the same cleanup
    private:internal Counter closeAttemptIntern(string attempt) {
        if (!session_attempts{attempt}.done) {
            session_attempts{attempt}.done = new Counter(1);
            if (*Queue q = session_attempts{attempt}.queue) {
                q.push({"type": "close"});
            }
        }
        return session_attempts{attempt}.done;
    }

    #! Registers an attempt's queue unless the close arrived first
    bool registerPersistentAttemptQueue(string attempt, string key, Queue q, object owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        # not canceled: the caller must learn that the queue is registered, as it removes it at the session's end
        return defer_thread_cancel(bool sub () {
            {
                AutoLock pqm_al(pqm_pin);
                if (pending_attempts_by_key{key} != attempt || session_attempts{attempt}.owner !== owner
                        || session_attempts{attempt}.done) {
                    return False;
                }
                remove pending_attempts_by_key{key};
                session_attempts{attempt}.queue = q;
                registerPersistentQueueIntern(key, q, NOTHING, owner, attempt);
            }
            places.sessionStarted(key);
            return True;
        });
    }

    #! Ends an attempt after its owner has finished cleanup, also on an exception or a nonpersistent response
    finishPersistentSessionAttempt(string attempt) {
        *hash<auto> state;
        {
            # pinned for the method: see @ref httpasyncio_lock_pin
            Mutex pqm_pin = persistent_queue_mutex;
            AutoLock pqm_al(pqm_pin);
            state = remove session_attempts{attempt};
            if (state && pending_attempts_by_key{state.key} == attempt) {
                remove pending_attempts_by_key{state.key};
            }
        }
        if (state.done) {
            state.done.dec();
        }
    }

    #! Registers a persistent queue for a connection
    /** Called by a handler pool thread when entering dedicated persistent mode.
        Subsequent requests on the same connection will be routed to the Queue
        instead of dispatching to a new pool thread.

        @param key the socket unique hash identifying the connection
        @param q the Queue to receive subsequent request hashes
        @param filter optional predicate selecting requests for this persistent session; it must return at once, as
        requests of the connection wait for it, and a cancellation of the thread does not end it

        @note The code that takes an HTTP/2 or HTTP/3 request from the queue ends the request's stream when it is done
        with the request, with @ref Qore::Socket::cleanupHttp2Stream() "Socket::cleanupHttp2Stream()" or
        @ref Qore::Socket::cleanupQuicStream() "Socket::cleanupQuicStream()": an HTTP/3 stream counts as open for the
        client until then; this includes the requests that are still in the queue when the session ends
    */
    registerPersistentQueue(string key, Queue q, *code<bool(hash<auto>)> filter, *object owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        # not canceled: the caller must learn that the queue is registered, as it removes it at the session's end
        defer_thread_cancel(sub () {
            {
                AutoLock pqm_al(pqm_pin);
                registerPersistentQueueIntern(key, q, filter, owner);
            }
            places.sessionStarted(key);
        });
    }

    private:internal registerPersistentQueueIntern(string key, Queue q, *code<bool(hash<auto>)> filter,
            *object owner, *string attempt) {
        persistent_queues{key} = {"queue": q, "filter": filter, "owner": owner, "attempt": attempt};
        persistent_session_tokens{getSessionToken(key)} = key;
    }

    #! Returns the session token of a connection's internal key
    /** The token is what the handlers of the connection's requests get as their session (\c cx.session_token): it
        identifies the session to the server's persistent-session APIs (see
        signalPersistentQueuesForSessionToken()), but it is not the internal key of the connection's asynchronous I/O
        operations, which is never given to a handler, and the key cannot be derived from it (qore#7251).

        It is \c "st1-" followed by the hex SHA-256 digest of a random secret of this controller followed by \a key,
        so it is the same for every request of one connection (of one QUIC session for HTTP/3) and different for
        every connection.  Only code that has the controller can compute it from a key, and handlers never get the
        controller; a key cannot be recovered from a token. It is computed for each request, and SHA-256 costs a
        fraction of HMAC-SHA256 there; a secret prefix is enough for what a token is: a token names only a session that
        the server registered under it (signalPersistentQueuesForSessionToken()), and the digests that a length
        extension of a token gives are those of strings with the padding bytes of SHA-256 in them, which are not the key
        of any connection.

        @param key the internal key of the connection (its socket's unique hash; for HTTP/3, the key of its QUIC
        session)

        @return the session token of the connection

        @since HttpServerAsyncIo 1.0
    */
    string getSessionToken(string key) {
        return SessionTokenPrefix + SHA256(session_token_secret + key);
    }

    #! Deregisters a persistent queue for a connection
    /** Called when the dedicated handler pool thread exits its persistent loop.

        @param key the socket unique hash identifying the connection
        @param expected_queue if given, remove only this queue; delayed cleanup from an earlier session
            must not remove a replacement session registered on the same connection

    */
    deregisterPersistentQueue(string key, *Queue expected_queue) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        defer_thread_cancel(sub () {
            AutoLock pqm_al(pqm_pin);
            if (expected_queue && persistent_queues{key}.queue !== expected_queue) {
                return;
            }
            if (persistent_queues{key}) {
                remove persistent_session_tokens{getSessionToken(key)};
            }
            remove persistent_queues{key};
        });
    }

    #! Routes a request to a persistent queue if one is still registered
    /** @param key the socket unique hash identifying the connection
        @param hdr the request headers to test against the filter (if any)
        @param entry the queue entry to push if routing succeeds
        @param before_push optional internal callback run while routing is
            committed but before the entry is pushed
        @return True if the request was pushed to the dedicated thread, False otherwise
    */
    bool pushPersistentQueue(string key, *hash<auto> hdr, hash<auto> entry,
            *code<nothing()> before_push) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        # Copy references under the lock, then release before invoking the filter
        # to avoid holding the mutex during a user-provided callback
        *code<bool(hash<auto>)> filter;
        *Queue queue;
        {
            AutoLock pqm_al(pqm_pin);
            if (!persistent_queues{key}) {
                return False;
            }
            filter = persistent_queues{key}.filter;
            queue = persistent_queues{key}.queue;
        }
        # Invoke the filter outside the lock
        try {
            if (filter && !filter(hdr)) {
                return False;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the request is handled as one that is not for the session: it must not be lost
            logIntern(LoggerLevel::ERROR, "Error in the filter of a persistent session: %s",
                log_get_masked_exception_summary(ex));
            return False;
        }

        AutoLock pqm_al(pqm_pin);
        *string attempt = persistent_queues{key}.attempt;
        if (!persistent_queues{key} || persistent_queues{key}.queue !== queue
                || (attempt && session_attempts{attempt}.done)) {
            return False;
        }
        if (before_push) {
            before_push();
        }
        queue.push(entry);
        return True;
    }

    private hash<auto> addPersistentQueueClosures(hash<auto> header_info, string own_key) {
        header_info.register_persistent_queue = sub (string key, Queue q,
                *code<bool(hash<auto>)> filter, *object owner) {
            HttpAsyncSocketIoController::checkPersistentQueueKey(key, own_key);
            self.registerPersistentQueue(key, q, filter, owner);
        };
        header_info.deregister_persistent_queue = sub (string key, *Queue expected_queue) {
            HttpAsyncSocketIoController::checkPersistentQueueKey(key, own_key);
            self.deregisterPersistentQueue(key, expected_queue);
        };
        return header_info;
    }

    #! Refuses a key of another connection to the persistent queue closures of a request (qore#6921)
    /** The closures are in the request's header information, which its handler gets: they register and deregister
        only the queue of the request's own connection (or HTTP/3 session)

        @throw PERSISTENT-QUEUE-ERROR the key is not that of the request's own connection
    */
    private static checkPersistentQueueKey(string key, string own_key) {
        if (key != own_key) {
            throw "PERSISTENT-QUEUE-ERROR", "the persistent queue of a request can be registered or deregistered "
                "only for its own connection";
        }
    }

    private bool routeRequestToPersistentQueue(string uh, hash<HttpConnectionInfo> conn_info) {
        Priv::HttpInFlightSlotGuard slot_guard(self, uh, \HttpAsyncSocketIoController::clearInFlightSlotOf());
        if (!pushPersistentQueue(uh, conn_info.hdr, {
            "type": "request",
            "conn_info": conn_info,
            "_slot_guard": slot_guard,
        }, sub () {
            # pinned where it is taken, so that a request with no persistent queue pays nothing: see
            # @ref httpasyncio_lock_pin
            RWLock route_m_pin = m;
            AutoWriteLock al(route_m_pin);
            *HttpConnectionSlot slot = connections{uh}.conn_slot;
            remove connections{uh};
            if (slot) {
                int sid = ++in_flight_seq;
                in_flight_slots{uh} = {"slot": slot, "id": sid};
                slot_guard.arm(sid);
            }
        })) {
            return False;
        }
        # without the lock of the queues, which the callback above runs under; the session has the request already: its
        # handler can have set the value, or have caused this object to be deleted
        try {
            logRequest(conn_info, LoggerLevel::DEBUG,
                "HTTP/1.x request routed to persistent queue: %y %s",
                uh, getLogRequestLine(conn_info.hdr.method, conn_info.hdr.path));
        } catch () {
        }
        return True;
    }

    #! Signals persistent queues for a closed connection to exit
    /** Called when a connection closes so that dedicated handler pool
        threads blocked on Queue::get() are unblocked and can exit cleanly.

        Also callable by trusted code that has the controller when a
        cooperative-abort path needs to terminate a specific
        persistent session immediately rather than wait for socket close
        or idle TTL; the server's persistent-session APIs, which handlers call with the session token, use
        signalPersistentQueuesForSessionToken().  Safe to call from any thread and idempotent: a
        no-op if no queue is registered under @c uh (e.g. the dedicated
        thread has already exited).

        @param uh the connection unique hash
        @param close_ack optional completion queue; when provided, the dedicated
            handler thread pushes a value only after its persistent-close
            callback and thread-local cleanup have completed
        @param owner if given, the session is closed only if this object (the handler) registered it

        @return @ref True when a close entry was queued, @ref False when no
            persistent queue was registered for @p uh
    */
    bool signalPersistentQueuesForConnection(string uh, *Queue close_ack, *object owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        # A disconnect or drain can arrive while the owner is still setting up the session.
        *string pending = (!owner && !close_ack) ? pending_attempts_by_key{uh} : NOTHING;
        if (pending) {
            closeAttemptIntern(pending);
        }
        return signalPersistentQueueIntern(uh, close_ack, owner) || exists pending;
    }

    #! Signals the persistent queue of the session with the given session token
    /** As signalPersistentQueuesForConnection(), for the session whose token (see getSessionToken()) is \a token:
        this is how the server's persistent-session APIs close the session that a handler names with its
        \c cx.session_token (qore#7251).  A value that is not the token of a registered session, such as the internal
        key of a connection, signals nothing.

        @param token the session token of the persistent session
        @param close_ack optional completion queue, as for signalPersistentQueuesForConnection()
        @param owner if given, the session is closed only if this object (the handler) registered it

        @return @ref True when a close entry was queued, @ref False when no persistent queue was registered for the
        session of @p token, or another owner registered it

        @since HttpServerAsyncIo 1.0
    */
    bool signalPersistentQueuesForSessionToken(string token, *Queue close_ack, *object owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        *string uh = persistent_session_tokens{token};
        if (!uh) {
            return False;
        }
        return signalPersistentQueueIntern(uh, close_ack, owner);
    }

    #! Signals the close of the persistent queue registered under the given key; the lock is held
    private:internal bool signalPersistentQueueIntern(string uh, *Queue close_ack, *object owner) {
        # a session is closed for an owner only if that owner registered it (qore#6921)
        if (owner && persistent_queues{uh} && persistent_queues{uh}.owner !== owner) {
            logIntern(LoggerLevel::DEBUG, "persistent queue %y not signalled: registered by another handler", uh);
            return False;
        }
        if (persistent_queues{uh}) {
            logIntern(LoggerLevel::DEBUG, "signalling persistent queue for closed connection: %y", uh);
            persistent_queues{uh}.queue.push({
                "type": "close",
                "close_ack": close_ack,
            });
            return True;
        }
        return False;
    }

    #! Signals all persistent queues whose keys start with the given prefix
    /** HTTP/3 uses one shared UDP listener socket and one poll operation for
        multiple QUIC sessions.  The controller connection key is therefore
        listener-scoped, while persistent handler queues remain session-scoped
        (\c listener:quic:session).  When the shared H3 operation closes, every
        persistent queue under that listener has to be released.

        @param prefix the persistent queue key prefix to match
    */
    private signalPersistentQueuesForPrefix(string prefix) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pqm_pin = persistent_queue_mutex;
        AutoLock pqm_al(pqm_pin);
        foreach string key in (keys persistent_queues) {
            if (key.startsWith(prefix)) {
                logIntern(LoggerLevel::DEBUG, "signalling persistent queue for closed connection: %y", key);
                persistent_queues{key}.queue.push({"type": "close"});
            }
        }
    }

    #! Returns the address and the port of a listener from its socket info, or only its address if it has no port
    /** A UNIX socket has no port; returns @ref nothing if the info has no address
    */
    private:internal static *string describeListener(hash<auto> si) {
        *string addr = si.address_desc ?? si.address;
        if (!addr) {
            return;
        }
        return si.port ? sprintf("%s:%d", addr, si.port) : addr;
    }

    #! Adds an HTTP listener to be managed
    /** @param listener the listener socket
        @param target the target to receive HTTP events
        @param ssl True if this is an HTTPS listener
        @param cert SSL certificate (SSLCertificate object or PEM/DER data, required if ssl)
        @param key SSL private key (SSLPrivateKey object or PEM/DER data, required if ssl)
        @param http_version HTTP version mode: "auto" (default), "1.0", "1.1", or "2.0"
        @param ssl_verify_flags SSL verify flags for client certificate verification; flags without
        @ref Qore::SSL_VERIFY_PEER "SSL_VERIFY_PEER" are refused, as the server would request no certificate
        @param ssl_accept_all_certs if True, accept all client certificates including self-signed
        @param get_remote_certs if True, capture remote (client) certificates: adds
        @ref Qore::SSL_VERIFY_PEER "SSL_VERIFY_PEER" to \a ssl_verify_flags
        @param max_request_body_size maximum request body size in bytes (0 = unlimited)
        @param http_listener optional HttpListenerInterface for handler dispatch and logging;
        when provided, this is passed to callbacks instead of the raw socket

        @throw CONTROLLER-ADD-LISTENER-ERROR the controller has stopped
        @throw PERMISSION-DENIED the class of \a target was authored by code restricted from the \c THREAD_CONTROL domain
        (see @ref Qore::check_thread_callable() "check_thread_callable()"); nothing is registered then
    */
    addListener(Socket listener, HttpAsyncTarget target, bool ssl = False,
            *union<SSLCertificate, string, binary> cert = NOTHING,
            *union<SSLPrivateKey, string, binary> key = NOTHING, string http_version = HttpVersionMode::Auto,
            int ssl_verify_flags = SSL_VERIFY_NONE, bool ssl_accept_all_certs = True,
            bool get_remote_certs = False, int max_request_body_size = 0,
            *HttpServer::HttpListenerInterface http_listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        @assert(listener, "listener socket cannot be null");
        @assert(target, "target cannot be null");
        @assert(!ssl || (cert && key), "SSL mode requires certificate and key");
        # the target's methods are called on other threads: checked before the listener is registered
        check_thread_callable(target, "HttpAsyncSocketIoController::addListener()");
        # as for an HTTP/3 listener: the server requests a certificate only with this flag
        if (ssl && get_remote_certs) {
            ssl_verify_flags |= SSL_VERIFY_PEER;
        }
        string lhash = get_object_unique_hash(listener);
        int registration;
        # the listener's address is read once here, so that the messages of failed TLS handshakes, a flood of which a
        # scanner can cause, do not take the socket's lock and build its info hash each time
        *string desc;
        try {
            hash<auto> socket_info = listener.getSocketInfo(False);
            desc = HttpAsyncSocketIoController::describeListener(socket_info);
        } catch () {
            # a socket that cannot tell its address is named by its hash
        }

        {
            AutoWriteLock al(m_pin);
            if (has_been_stopped) {
                throw "CONTROLLER-ADD-LISTENER-ERROR",
                    sprintf("cannot add listener %s: controller has been stopped", lhash);
            }
            @assert(!listeners{lhash}, "listener already registered: %s", lhash);
            *HttpConnectionLimit conn_limit = remove pending_conn_limits{lhash};
            listener_states{lhash} = newDrainState(http_listener ?? listener, http_listener);
            registration = ++registration_seq;
            listeners{lhash} = <HttpListenerInfo>{
                "registration": registration,
                "listener": listener,
                "target": target,
                "ssl": ssl,
                "cert": cert,
                "key": key,
                "http_version": http_version,
                "ssl_verify_flags": ssl_verify_flags,
                "ssl_accept_all_certs": ssl_accept_all_certs,
                "get_remote_certs": get_remote_certs,
                "max_request_body_size": max_request_body_size,
                "http_listener": http_listener,
                "http_listener_hash": http_listener ? get_object_unique_hash(http_listener) : NOTHING,
                "desc": desc,
                "conn_limit": conn_limit,
            };
            # a listener added again is no longer removed
            remove removed_listeners{http_listener ? get_object_unique_hash(http_listener) : lhash};
        }
        # a listener whose accept operations cannot be made, as with verification flags or a certificate that are not
        # valid, is not kept, so that it can be added again
        on_error defer_thread_cancel(sub () {
            removeListenerIntern(lhash, listener, registration);
        });

        # Submit N concurrent accept operations
        for (int i = 0; i < DefaultAcceptOps; ++i) {
            submitAcceptOp(listener, target, ssl, cert, key, http_version, lhash, registration);
        }

        @debug(logIntern(LoggerLevel::DEBUG, "addListener: registered listener %s with %d accept ops",
            lhash, DefaultAcceptOps));
        logIntern(LoggerLevel::INFO, "Added listener %y (SSL: %y, HTTP version: %y)", lhash, ssl, http_version);
    }

    #! Submits an accept operation of a listener after a delay, on a timer of the async I/O controller (qore#8029)
    /** The timer belongs to the listener (its owner), so that the cancellation of the listener's operations when it
        stops accepting (see stopAccepting()) cancels it; when it fires, the operation is submitted only if the
        listener still accepts connections (submitAcceptOp() checks the listener's stop under its lock).  The timer
        holds this controller until it has run, as the operations do (see submitConnectionOpIntern(), qore#6967).

        @param listener the listening socket; nullable, as handleAcceptResult() passes its own nullable socket, which
        another thread can have deleted after its test (qore#7760): a socket with no value when the timer fires (also
        one deleted after the timer was started) stops the listener's accepts, which is logged once, as does a failure
        of the submission for a socket deleted then (see endFailedAcceptReplenish())
        @param target the async target; nullable, as handleAcceptResult() passes its own nullable target: a target that
        was deleted is given to the operation, whose completion stops the listener's accepts (qore#8011)
        @param delay the delay in milliseconds
    */
    private submitAcceptOpLater(*Socket listener, *HttpAsyncTarget target, bool ssl,
            *union<SSLCertificate, string, binary> cert, *union<SSLPrivateKey, string, binary> key,
            string http_version, string owner, int registration, int delay) {
        HttpAsyncSocketIoController ctrl @= self;
        # the timer is added and recorded under the lock, which the timer takes when it fires, so that it forgets
        # itself only after it has been recorded; it is added only for a registration of the listener that is
        # still live and accepting, so that nothing is recorded for a listener that has stopped or been removed
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoWriteLock al(m_pin);
        *hash<HttpListenerInfo> li = listeners{owner};
        if (!li || stopping || server_draining || stopped_accepting{owner}) {
            return;
        }
        if (registration && li.registration != registration) {
            return;
        }
        hash<string, int> timer;
        timer.id = controller.addTimerDelay(delay, sub () {
            # pinned for the callback: see @ref httpasyncio_lock_pin
            RWLock ctrl_m_pin = ctrl.m;
            bool go;
            {
                AutoWriteLock cal(ctrl_m_pin);
                ctrl.forgetAcceptTimer(owner, timer.id);
                # the registration that scheduled the retry must still be the listener's: a listener that was
                # removed and added again under the same hash is not served by it
                *hash<HttpListenerInfo> cur = ctrl.listeners{owner};
                go = !ctrl.stopping && !ctrl.server_draining && cur && cur.registration == registration
                    && !ctrl.stopped_accepting{owner};
            }
            if (!go) {
                return;
            }
            # a deleted listening socket accepts no connection (qore#8017)
            if (!listener) {
                ctrl.stopAcceptingOfDeleted(owner, "listening socket", registration);
                return;
            }
            # the registration is checked once more by submitAcceptOp(), under the lock that serializes the submission
            # with the removal and the stop of the listener, so a removal that follows the check above is not missed
            try {
                ctrl.submitAcceptOp(listener, target, ssl, cert, key, http_version, owner, registration);
            } catch (hash<ExceptionInfo> ex) {
                # a socket deleted by then stops the listener's accepts, and so does another error, which is logged
                # without a logger that fails keeping the timer from ending (qore#8017, qore#8029, qore#8699)
                ctrl.endFailedAcceptReplenish(ex, owner, listener, registration);
            }
        }, owner);
        accept_timers{owner}{timer.id.toString()} = True;
    }

    #! Forgets the timer of an accept operation of a listener; called with #m held
    private:internal forgetAcceptTimer(string owner, int id) {
        if (accept_timers{owner}) {
            remove accept_timers{owner}{id.toString()};
            if (!accept_timers{owner}) {
                remove accept_timers{owner};
            }
        }
    }

    #! Takes the IDs of the timers of the accept operations of a listener, to be canceled outside the lock; called
    #! with #m held
    private:internal list<int> takeAcceptTimers(string owner) {
        list<int> ids = map $1.toInt(), keys (remove accept_timers{owner} ?? {});
        return ids;
    }

    #! Cancels timers of accept operations
    private:internal cancelAcceptTimers(*list<int> ids) {
        foreach int id in (ids) {
            try {
                controller.cancelTimer(id);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("cancelling accept retry timer " + id.toString(), ex);
            }
        }
    }

    #! Adds a QUIC/HTTP/3 listener (UDP) to be managed
    /** @param listener the UDP listener socket (already bound via bindINET with SOCK_DGRAM)
        @param target the target to receive HTTP events
        @param cert SSL certificate for QUIC TLS handshake
        @param key SSL private key for QUIC TLS handshake
        @param http_listener the HTTP listener associated with this UDP listener
        @param ssl_verify_flags SSL peer certificate verification flags
        @param ssl_accept_all_certs whether to accept untrusted peer certificates
        @param get_remote_certs whether to capture peer certificates
        @param max_request_body_size maximum request body size in bytes (0 = unlimited); a body that exceeds it
        while it is buffered before the request is dispatched is answered with 413, and the client is asked to
        stop sending it

        @note QUIC uses UDP and handles TLS 1.3 as part of the QUIC handshake.
        The socket must already be bound to a UDP port before calling this method.

        @throw CONTROLLER-ADD-LISTENER-ERROR the controller has stopped
        @throw PERMISSION-DENIED the class of \a target was authored by code restricted from the \c THREAD_CONTROL domain
        (see @ref Qore::check_thread_callable() "check_thread_callable()"); nothing is registered then
    */
    addQuicListener(Socket listener, HttpAsyncTarget target, *union<SSLCertificate, string, binary> cert,
            *union<SSLPrivateKey, string, binary> key,
            HttpServer::HttpListenerInterface http_listener,
            int ssl_verify_flags = SSL_VERIFY_NONE, bool ssl_accept_all_certs = True,
            bool get_remote_certs = False, int max_request_body_size = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        @assert(listener, "listener socket cannot be null");
        @assert(target, "target cannot be null");
        @assert(cert && key, "QUIC requires certificate and key for TLS 1.3");
        # as in addListener()
        check_thread_callable(target, "HttpAsyncSocketIoController::addQuicListener()");
        string lhash = get_object_unique_hash(listener);

        # Set up SSL certificate and key BEFORE registering the listener,
        # so a failure here doesn't leave a stale entry in the map
        if (cert instanceof SSLCertificate) {
            listener.setCertificate(cert);
        }
        if (key instanceof SSLPrivateKey) {
            listener.setPrivateKey(key);
        }

        # Configure SSL verification mode for mTLS (mutual TLS) if requested
        if (get_remote_certs) {
            ssl_verify_flags |= SSL_VERIFY_PEER;
        }
        # a server asks for no certificate without SSL_VERIFY_PEER, whatever the other flags say
        if (ssl_verify_flags && !(ssl_verify_flags & SSL_VERIFY_PEER)) {
            throw "CONTROLLER-ADD-LISTENER-ERROR", sprintf("SSL verification flags %d without SSL_VERIFY_PEER request "
                "no client certificate; add SSL_VERIFY_PEER, or give SSL_VERIFY_NONE", ssl_verify_flags);
        }
        if (ssl_verify_flags != SSL_VERIFY_NONE) {
            listener.setSslVerifyMode(ssl_verify_flags);
        }
        listener.acceptAllCertificates(ssl_accept_all_certs);
        # the HTTP/3 sessions of the listener take the limit of the header list from its socket (qore#6867)
        if (max_header_size > 0) {
            listener.setMaxHeaderSize(max_header_size);
        }
        hash<auto> socket_info = listener.getSocketInfo(False);
        string http_listener_hash = get_object_unique_hash(http_listener);
        # the connection entry of the listener's requests (see handleHttp3Request()), with the target, which a
        # request copies as it is, also when another thread has deleted the target (qore#8067); its stream_op is set
        # when the listener's operation is created (submitQuicAcceptOp()); its context is the listener's
        hash<HttpActiveConnectionInfo> h3_conn = <HttpActiveConnectionInfo>{
            "sock": listener,
            "listener": http_listener,
            "cx": cast<hash>({
                "peer": {
                    "address": "quic",
                    "address_desc": "quic",
                    "port": 0,
                    "family": AF_INET,
                    "familystr": "ipv4",
                },
                "socket": socket_info,
            }),
            "target": target,
            "state": HttpConnectionState::Http3,
            "is_http2": False,
            "ssl": True,
        };

        {
            AutoWriteLock al(m_pin);
            if (has_been_stopped) {
                throw "CONTROLLER-ADD-LISTENER-ERROR",
                    sprintf("cannot add QUIC listener %s: controller has been stopped", lhash);
            }
            @assert(!listeners{lhash}, "listener already registered: %s", lhash);
            *HttpConnectionLimit conn_limit = remove pending_conn_limits{lhash};
            listener_states{lhash} = newDrainState(http_listener, http_listener);
            listeners{lhash} = <HttpListenerInfo>{
                "registration": ++registration_seq,
                "listener": listener,
                "target": target,
                "ssl": True,
                "cert": cert,
                "key": key,
                "http_version": HttpVersionMode::H3,
                "ssl_accept_all_certs": ssl_accept_all_certs,
                "ssl_verify_flags": ssl_verify_flags,
                "get_remote_certs": get_remote_certs,
                "http_listener": http_listener,
                "http_listener_hash": http_listener_hash,
                "socket_info": socket_info,
                "max_request_body_size": max_request_body_size,
                "h3_conn": h3_conn,
                "conn_limit": conn_limit,
            };
            quic_listener_hash_by_http_listener{http_listener_hash} = lhash;
            # a listener added again is no longer removed
            remove removed_listeners{http_listener_hash};
        }
        # Remove listener from map if submitQuicAcceptOp fails
        on_error defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            remove listeners{lhash};
            remove listener_states{lhash};
            remove quic_listener_hash_by_http_listener{http_listener_hash};
        });

        # Submit QUIC accept operation
        submitQuicAcceptOp(listener, target, lhash);

        logIntern(LoggerLevel::INFO, "Added QUIC/HTTP/3 listener %y", lhash);
    }

    #! Returns the drain state of a listener that is registered (qore#7692)
    /** @param listener_obj the listener object of the listener's connections
        @param http_listener the listener interface, whose dispatch Counter counts the listener's HTTP/1.1 dispatches;
        without one (or if it has none), the dispatches are counted by the controller's Counter
    */
    private HttpListenerDrainState newDrainState(object listener_obj, *HttpServer::HttpListenerInterface http_listener) {
        HttpListenerDrainState lds();
        lds.listener_obj = listener_obj;
        # a listener's Counter that was deleted is no value for its class type (qore#7760), for which
        # getDispatchCounter() raises an exception: the controller's Counter is used then; the listener's requests
        # are refused, as they cannot be counted (qore#8005)
        *Counter c;
        if (http_listener) {
            try {
                c = http_listener.getDispatchCounter();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "RUNTIME-TYPE-ERROR") {
                    rethrow;
                }
            }
        }
        lds.dispatch_count = c ?? dispatch_count;
        return lds;
    }

    #! Stops accepting new connections and sessions on the given listener, whose stop has started (qore#7690)
    /** A TCP listener's accept operations are canceled and none is submitted again, and its listening socket is
        closed, so that a client that connects now is refused at once; an HTTP/3 listener refuses new sessions and
        sends its sessions a \c GOAWAY notice, and its operation ends when its sessions have ended.  The connections in
        progress of the listener are served; removeListener() removes the listener when its stop ends.

        Does nothing for a listener that is not registered or that stopped accepting already.

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    stopAccepting(Socket listener) {
        stopAccepting(get_object_unique_hash(listener));
    }

    #! Stops accepting new connections and sessions on the listener with the given hash, whose stop has started
    /** As stopAccepting(Socket), for a listener that is given by its hash, as for a listener object that was deleted,
        which is no value for its class type (qore#7760, qore#8017)

        @param listener_hash the result of @ref Qore::get_object_unique_hash() for the listener
        (of an HttpListener, or of the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    stopAccepting(string listener_hash) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        string lhash;
        {
            AutoReadLock al(m_pin);
            resolveListenerHashUnlocked(listener_hash, \lhash);
        }
        stopAcceptingIntern(lhash);
    }

    #! Stops accepting new connections and sessions on the listener registered with the given hash (see stopAccepting())
    /** The stop claims the listener under the lock that serializes the submission of accept operations with the stop
        and the removal of a listener (\c accept_submit_m), and keeps it until the listener's operations are canceled
        and its listening socket is closed: a removal of the listener, and so its addition again under the same hash
        (a new registration), waits for that lock, so that the cancellation and the close reach only the registration
        that the stop claimed (qore#8199)

        @param lhash the hash that the listener is registered with in \c listeners
        @param registration the registration of the listener that the stop is for, as decided by the caller (the
        result of an operation of that registration); \c 0 for the current registration: a stop for another
        registration than the current one (the listener was removed and added again since the caller's decision)
        stops nothing

        @return @ref True "True" if this call stopped the listener's accepts, @ref False "False" if the listener is not
        registered, is registered with another registration than the one given, or stopped accepting already; once the
        stop is claimed, no exception is raised (the errors of the cancellation, of the close and of the logger are
        logged or ignored), so that the caller always learns of the stop (qore#8699)
    */
    private:internal bool stopAcceptingIntern(string lhash, int registration = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        Mutex asm_pin = accept_submit_m;
        *hash<HttpListenerInfo> linfo;
        list<int> retry_timers = ();
        # the errors of the cancellation and of the close, logged after accept_submit_m is released: the logger runs
        # the application's code synchronously, which can stop or remove a listener, and a lock that this thread holds
        # would raise LOCK-ERROR there
        list<hash<auto>> errors = ();
        # the claim, the owner-scoped cancellation and the close of the claimed listening socket are serialized with
        # the submission of accept operations and with the removal of the listener (and so its addition again under the
        # same hash): they reach only the claimed registration (qore#8199)
        {
            AutoLock asm_al(asm_pin);
            {
                AutoWriteLock al(m_pin);
                linfo = listeners{lhash};
                if (!linfo || stopped_accepting{lhash} || (registration && linfo.registration != registration)) {
                    return False;
                }
                stopped_accepting{lhash} = True;
                # the delayed accept operations of the listener and its series of errors end with its stop
                retry_timers = takeAcceptTimers(lhash);
                accept_backoff.forget(lhash);
                remove h3_logged_errors{lhash};
                handshake_failures.forget(lhash);
                # the operation of an HTTP/3 listener ends when its sessions have been drained: it is counted for the
                # drain of the listener from here on, before the operation can end (qore#7692)
                *HttpListenerDrainState lds = listener_states{lhash};
                # an operation that has ended already is not waited for (qore#8016)
                if (linfo.http_version == HttpVersionMode::H3 && lds && !lds.h3_token && !lds.h3_op_ended) {
                    lds.h3_token = HttpDrainToken::make(lds.drain_conns);
                    ++h3_stop_tokens;
                }
            }
            if (linfo.http_version != HttpVersionMode::H3) {
                # an accept operation that is being replenished is either submitted before the cancel, or sees the flag
                # set above and is not submitted (see submitAcceptOp())
                try {
                    controller.cancelByOwner(lhash);
                } catch (hash<ExceptionInfo> ex) {
                    push errors, {"action": "canceling the accept operations of listener " + lhash, "ex": ex};
                }
                # a listening socket that was deleted is no value (qore#7760), and needs no close (qore#8017)
                if (*Socket ls = linfo.listener) {
                    try {
                        ls.shutdown();
                        ls.close();
                    } catch (hash<ExceptionInfo> ex) {
                        # a socket whose deletion is in progress is closed by it
                        if (ex.err != "OBJECT-ALREADY-DELETED") {
                            push errors, {"action": "closing listening socket " + lhash, "ex": ex};
                        }
                    }
                }
            }
        }
        cancelAcceptTimers(retry_timers);
        if (linfo.http_version == HttpVersionMode::H3) {
            # each session is sent a GOAWAY notice and is closed when its requests end; the operation is woken to start
            # at once
            if (*Socket ls = linfo.listener) {
                try {
                    ls.drainHttpConnection();
                    wakeSocketIfPresent(ls, lhash, "drain");
                } catch (hash<ExceptionInfo> ex) {
                    push errors, {"action": "refusing the new sessions of HTTP/3 listener " + lhash, "ex": ex};
                }
            }
        }
        foreach hash<auto> e in (errors) {
            logShutdownException(e.action, e.ex);
        }
        logIntern(LoggerLevel::INFO, "Listener %y accepts no new connections", lhash);
        return True;
    }

    #! Returns True if the listener with the given hash accepts no new connections or sessions (see stopAccepting())
    private bool stopsAccepting(string lhash) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoReadLock al(m_pin);
        return stopped_accepting{lhash} ?? False;
    }

    #! Starts the drain of a listener whose stop has started; returns at once (qore#7692)
    /** The listener stops accepting (see stopAccepting()) if it has not already, and each of its connections closes
        when it has answered the requests that it has:
        - HTTP/1.1: an idle keep-alive connection is closed at once; a request in progress is answered with
          \c Connection: \c close and the connection is closed after the response; a request that arrived on a
          persistent connection before its response was sent is answered too, with \c Connection: \c close
        - HTTP/2: a \c GOAWAY frame tells the client the last stream that the server processed; the connection is
          closed when its open streams have ended
        - HTTP/3: each session is sent a \c GOAWAY notice and is closed when its requests have ended; the listener's
          operation ends after its last session

        The event streams of the listener's connections end after the data that they have queued, and the persistent
        handler sessions of its connections are told to end.  The connections of the other
        listeners are not affected.  Use waitListenerDrain() to wait for the drain to end, and
        closeListenerConnections() afterwards to close the connections that are left.

        Does nothing for a listener that is not registered, whose drain has started already (its timeout is not
        changed), whose connections were closed, or while the controller stops.

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)
        @param drain_timeout the maximum time that waitListenerDrain() waits for the drain, from now

        @return @ref True if the drain of the listener runs (started now or before), @ref False if it does not

        @since HttpServerAsyncIo 1.0
    */
    bool startListenerDrain(Socket listener, timeout drain_timeout) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # no new connection or session is accepted first; for an HTTP/3 listener, this sends the GOAWAY notices
        stopAccepting(listener);
        string lhash;
        hash<auto> snap;
        list<AbstractSseConnection> sse_list = ();
        bool h3 = False;
        {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> linfo = resolveListenerUnlocked(listener, \lhash);
            *HttpListenerDrainState lds = listener_states{lhash};
            if (!linfo || !lds || stopping) {
                return False;
            }
            if (lds.draining || lds.closed) {
                return lds.draining && !lds.closed;
            }
            lds.draining = True;
            lds.deadline_us = clock_get_monotonic_us() + drain_timeout * 1000;
            ++listener_drains;
            draining = True;
            # an HTTP/3 listener's connections are its sessions, which its operation drains; the operation is counted
            # by its token (stopAccepting())
            h3 = (linfo.http_version == HttpVersionMode::H3);
            if (!h3) {
                snap = takeDrainSnapshotUnlocked(lds, lds.drain_conns);
            }
            # the event streams of an HTTP/3 listener are registered with the listener's entry
            sse_list = getSseStreamsUnlocked(h3 ? (lhash + ":quic",) : snap.keys);
        }
        logIntern(LoggerLevel::INFO, "Async HTTP drain of listener %y started: %d connection(s) to drain", lhash,
            h3 ? 1 : snap.keys.size());
        if (snap) {
            startSnapshotDrain(snap);
        }
        endDrainingSseStreams(remove sse_list);
        # the persistent handler sessions of the listener's connections end, as they have no end that a drain could
        # wait for
        if (h3) {
            signalPersistentQueuesForPrefix(lhash + ":");
        } else {
            foreach string uh in (snap.keys) {
                signalPersistentQueuesForConnection(uh);
            }
        }
        return True;
    }

    #! Waits for the drain of a listener started with startListenerDrain() to end (qore#7692)
    /** The drain ends when every HTTP/1.1 request of the listener dispatched to a handler has been answered and every
        connection of the listener that the drain counts has been closed (for an HTTP/3 listener: when its operation
        has ended after its last session); the wait is woken by the last of these events.  It waits at most until the
        drain timeout given to startListenerDrain() has passed since the drain started.

        A wait in the thread of an HTTP/1.1 request of the listener (a stop of the listener that the request runs)
        does not wait for that request, which ends only when the stop has returned.

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)

        A wait in the thread of an HTTP/2 or HTTP/3 request of the listener does not wait for the request's own
        connection (for HTTP/3: for the listener's sessions, which are counted together).

        @return @ref True if the drain ended, or if the listener is no longer registered (the controller stopped,
        which closed its connections); @ref False if the timeout expired first, or if no drain of the listener was
        started

        @since HttpServerAsyncIo 1.0
    */
    bool waitListenerDrain(Socket listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *HttpListenerDrainState lds;
        {
            AutoReadLock al(m_pin);
            string lhash;
            *hash<HttpListenerInfo> linfo = resolveListenerUnlocked(listener, \lhash);
            if (!linfo) {
                # the listener is no longer registered: the controller stopped, which closed its connections
                return True;
            }
            lds = listener_states{lhash};
        }
        if (!lds || !lds.draining) {
            return False;
        }
        # the listener's Counter, which is no value if it was deleted after the listener was registered (qore#7760):
        # it then has no count to end or to wait for (qore#8005); a listener whose Counter was deleted before it was
        # registered has the controller's Counter (see newDrainState())
        *Counter dc = lds.dispatch_count;
        if (dc) {
            endOwnDispatch((dc,));
        }
        # an HTTP/2 or HTTP/3 request that waits for the drain of its own listener does not wait for its own
        # connection
        if (*string own_uh = Priv::running_stream_conn) {
            endOwnStreamConnection(lds, own_uh);
        }
        # the requests in handlers first: a connection that has one has no entry, and so no drain token, until its
        # dispatch ends, which gives it one
        list<Counter> cs;
        if (dc) {
            cs = (dc, lds.drain_conns);
        } else {
            cs = (lds.drain_conns,);
        }
        return waitCounters(cs, lds.deadline_us);
    }

    #! Exempts the HTTP/2 or HTTP/3 connection of the calling request from the drain of its own listener
    /** The connection ends only when the wait for the drain has returned: an HTTP/2 connection is no longer counted
        by the listener's drain; for HTTP/3, whose sessions are counted together by the listener's token, the drain
        no longer waits for the listener's operation
    */
    private endOwnStreamConnection(HttpListenerDrainState lds, string uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *HttpDrainToken h3_token;
        {
            AutoWriteLock al(m_pin);
            *hash<HttpActiveConnectionInfo> ci = connections{uh};
            if (!ci || stateOfEntryUnlocked(uh, ci) !== lds) {
                return;
            }
            if (ci.state == HttpConnectionState::Http3 || ci.state == HttpConnectionState::Http3Sending) {
                if (lds.h3_token) {
                    h3_token = remove lds.h3_token;
                    --h3_stop_tokens;
                }
            } else {
                # also when the entry gets another token later (see addDrainCountersUnlocked())
                lds.exempt{uh} = True;
                if (ci.drain_token) {
                    ci.drain_token.exempt(lds.drain_conns);
                }
            }
        }
        # released outside the lock
        delete h3_token;
    }

    #! Closes the connections of a listener whose stop has started (qore#7692)
    /** Every connection of the listener that is left is closed at once: its operation is canceled and its socket is
        closed before this method returns (the sessions of an HTTP/3 listener are sent a \c CONNECTION_CLOSE); its
        delayed responses, SSE streams and persistent handler sessions are ended.  An accept of the listener whose
        completion is in progress ends first, and a connection accepted afterwards is closed, not registered.  The
        response of a request of the listener whose handler returns after this may be answered partially or not at
        all; its connection is closed (qore#5991).  The drain of the listener ends; the listener stays registered
        until removeListener() is called.

        Can be called more than once: a call closes the connections of the listener that were registered after the
        previous one (by requests whose handlers returned since then).

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    closeListenerConnections(Socket listener) {
        closeListenerConnections(get_object_unique_hash(listener));
    }

    #! Closes the connections of the listener with the given hash, whose stop has started
    /** As closeListenerConnections(Socket), for a listener that is given by its hash, as for a listener object that
        was deleted, which is no value for its class type (qore#7760, qore#8017)

        @param listener_hash the result of @ref Qore::get_object_unique_hash() for the listener
        (of an HttpListener, or of the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    closeListenerConnections(string listener_hash) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        string lhash;
        *hash<HttpListenerInfo> linfo;
        {
            AutoReadLock al(m_pin);
            linfo = resolveListenerHashUnlocked(listener_hash, \lhash);
        }
        if (!linfo) {
            return;
        }
        # the accept completions of a TCP listener that are in progress (their accept operations were canceled when
        # the listener stopped accepting, after they completed) end first, so that a connection that one of them
        # registers is closed below, and none is registered after this call (see acceptRefusedUnlocked()); a
        # completion that has not started is discarded, which closes its socket.  Not for an HTTP/3 listener, whose
        # operation's completions can run requests: its sessions are ended with its operation below
        if (linfo.http_version != HttpVersionMode::H3) {
            try {
                controller.flushCallbacksByOwner(lhash);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("waiting for the accept completions of listener " + lhash, ex);
            }
        }
        hash<string, hash<HttpActiveConnectionInfo>> conns = {};
        list<Socket> socks = ();
        list<AbstractPollOperation> stream_ops = ();
        {
            AutoWriteLock al(m_pin);
            linfo = resolveListenerHashUnlocked(listener_hash, \lhash);
            *HttpListenerDrainState lds = listener_states{lhash};
            if (!linfo || !lds) {
                return;
            }
            lds.closed = True;
            # the drain of the listener has ended: its connections are closed below; lds.closed stays set for the
            # results of the requests that return later (L3, qore#7692)
            if (lds.draining) {
                lds.draining = False;
                --listener_drains;
                draining = server_draining || listener_drains > 0;
            }
            # a request that returns from now on closes its connection, and a connection submitted from now on is
            # canceled (see handleRequestResult() and submitConnectionOpIntern(), qore#5991); a listener object that
            # was deleted is no value (qore#7760), and is not recorded: its connections, which refer to the deleted
            # object, are ended when the controller stops (qore#8017)
            *object conn_listener = linfo.http_listener ?? linfo.listener;
            purgeRemovedListeners();
            if (conn_listener) {
                removed_listeners{linfo.http_listener_hash ?? lhash} := conn_listener;
                have_removed_listeners = True;
            }
            foreach string uh in (keys connections) {
                hash<HttpActiveConnectionInfo> ci = connections{uh};
                if (stateOfEntryUnlocked(uh, ci) !== lds) {
                    continue;
                }
                conns{uh} = ci;
                # an HTTP/3 entry's operation is the listener's (HttpListenerInfo::h3op), aborted below
                if (ci.state != HttpConnectionState::Http3 && ci.state != HttpConnectionState::Http3Sending) {
                    push socks, ci.sock;
                    if (ci.stream_op) {
                        push stream_ops, ci.stream_op;
                    }
                }
                remove connections{uh};
                remove conn_states{uh};
                remove sse_streams{uh};
            }
        }
        logIntern(LoggerLevel::INFO, "Async HTTP listener %y: closing %d connection(s)", lhash, conns.size());
        bool h3 = (linfo.http_version == HttpVersionMode::H3);
        # the requests that still wait for a handler are refused while their connections can tell the clients; the
        # sessions of an HTTP/3 listener have keys that start with that of its entry
        foreach string conn in (keys conns) {
            places.refuseWaiting(conn);
        }
        if (h3) {
            # an entry whose listener object was deleted is not among them
            places.refuseWaiting(lhash + ":quic:");
        }
        # the operation of an HTTP/3 listener, which has its sessions
        if (h3 && linfo.h3op) {
            push stream_ops, linfo.h3op;
        }
        # the operations of the multiplexed connections are aborted, so that the handler threads that wait for their
        # streams are woken: an HTTP/2 client is sent a GOAWAY first (if the drain did not send it, RFC 9113 section
        # 6.8), and an HTTP/3 session is sent a GOAWAY and a CONNECTION_CLOSE
        foreach AbstractPollOperation sop in (stream_ops) {
            if (sop instanceof Http2PollOperation) {
                try {
                    cast<Http2PollOperation>(sop).sendShutdownGoaway();
                } catch (hash<ExceptionInfo> ex) {
                    logIntern(LoggerLevel::DEBUG, "Async HTTP listener %y: no HTTP/2 GOAWAY sent: %s", lhash,
                        log_get_masked_exception_summary(ex));
                }
            } else if (!(sop instanceof Http3ServerPollOperation)) {
                continue;
            }
            try {
                sop.abort();
            } catch (hash<ExceptionInfo> ex) {
                # an operation that has ended already
                logIntern(LoggerLevel::DEBUG, "Async HTTP listener %y: abort: %s", lhash,
                    log_get_masked_exception_summary(ex));
            }
        }
        if (h3) {
            # the accept operation of the HTTP/3 listener
            try {
                controller.cancelByOwner(lhash);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("canceling the operation of HTTP/3 listener " + lhash, ex);
            }
        }
        list<string> conn_keys = keys conns;
        foreach string uh in (conn_keys) {
            try {
                controller.cancelByOwner(uh);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("canceling connection owner " + uh, ex);
            }
        }
        foreach Socket sock in (socks) {
            try {
                controller.cancelAndClose(sock);
            } catch (hash<ExceptionInfo> ex) {
                logShutdownException("closing connection " + get_object_unique_hash(sock), ex);
            }
        }
        cancelDelayedResponses(conn_keys);
        reportSentResponses(conns);
        # the streams of the connections have ended
        endSseStreams(conns);
        if (h3) {
            notifyH3StreamsEnded(linfo.h3op);
            signalPersistentQueuesForPrefix(lhash + ":");
        }
        foreach string uh in (conn_keys) {
            signalPersistentQueuesForConnection(uh);
        }
        # the entries are released here, outside the lock: their drain tokens decrement the drains' Counters
        conns = {};
    }

    #! Waits for the HTTP/1.1 requests of a listener that are dispatched to a handler to end (qore#7692)
    /** Called after closeListenerConnections(): each such request ends when its handler returns, and its connection
        is then closed.  A wait in the thread of a request of the listener does not wait for that request.

        The wait has no timeout; every request that is counted ends:
        - a request whose handler-pool task cannot run its body because the target's saveDispatchContext() raises an
          exception ends its dispatch without being handled, and its connection is closed (see runDispatchBody(),
          qore#7769)
        - a request whose task is still queued when the controller stops is run: the controller stops its pool with
          stopWait(), which runs every queued task (and waits for a thread to run it when a thread limit is reached)
        - when the controller is stopped in a task of its own pool and the thread that stops the pool cannot be
          started (a thread limit), the pool is not stopped: its queued tasks keep it alive (a task refers to its
          pool), also when start() replaces it or the controller is deleted, and run when a worker can be started
          (qore#7784)
        - a request whose task never runs it ends its dispatch (see dispatchTaskRunner(), qore#7784): the pool
          canceled the task (it was stopped with ThreadPool::stop(), or deleted, before a worker took the task; the
          pool's callback for its canceled tasks ends the dispatch in the pool's thread after it has stopped, with the
          context of the task's submission), or the task could not call the controller, which was deleted; a request
          whose result cannot be handled as the controller was deleted while it ran ends its dispatch too.  The
          request is not handled, and its connection is closed

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    waitListenerDispatches(Socket listener) {
        waitListenerDispatches(get_object_unique_hash(listener));
    }

    #! Waits for the HTTP/1.1 requests of the listener with the given hash that are dispatched to a handler to end
    /** As waitListenerDispatches(Socket), for a listener that is given by its hash, as for a listener object that was
        deleted, which is no value for its class type (qore#7760, qore#8017)

        @param listener_hash the result of @ref Qore::get_object_unique_hash() for the listener
        (of an HttpListener, or of the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    waitListenerDispatches(string listener_hash) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *Counter dc;
        {
            AutoReadLock al(m_pin);
            string lhash;
            resolveListenerHashUnlocked(listener_hash, \lhash);
            dc = listener_states{lhash}.dispatch_count;
        }
        if (!dc) {
            return;
        }
        endOwnDispatch((dc,));
        dc.waitForZero();
    }

    #! @cond nodoc
    #! Returns @ref True if the calling thread runs a request of the given listener (qore#7692)
    /** An HTTP/1.1 request that the controller dispatched (also an inline request or the preparation of a request on
        a callback dispatcher worker), or an HTTP/2 or HTTP/3 request on a connection of the listener: a call in such
        a thread does not wait for a stop of the listener, which waits for the request

        @param listener the listener (an HttpListener, or the UDP socket of an HTTP/3 listener)
    */
    bool isCallerRequestOf(Socket listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *Counter own = Priv::running_dispatch;
        *string own_uh = Priv::running_stream_conn;
        if (!own && !own_uh) {
            return False;
        }
        AutoReadLock al(m_pin);
        string lhash;
        resolveListenerUnlocked(listener, \lhash);
        *HttpListenerDrainState lds = listener_states{lhash};
        if (!lds) {
            return False;
        }
        # the listener's Counter, which is no value if it was deleted (qore#8005)
        *Counter dc = lds.dispatch_count;
        if (own && own === dc && own !== dispatch_count) {
            return True;
        }
        return own_uh && connections{own_uh} && stateOfEntryUnlocked(own_uh, connections{own_uh}) === lds;
    }

    #! Returns the number of connections of the given listener that the controller has (for tests)
    /** A connection whose HTTP/1.1 request is dispatched to a handler is not counted until its result has been
        handled; the sessions of an HTTP/3 listener count as one connection while its operation runs.

        @param listener the listener object that the connections were accepted for (an HttpListener; the
        HttpListenerInterface of a QUIC listener): a connection is counted if its entry refers to this object, or, while
        the listener is registered, to its drain state (such as a WebSocket connection, whose entry refers to the
        listener's view for its handlers)
    */
    int getListenerConnectionCount(HttpServer::HttpListenerInterface listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoReadLock al(m_pin);
        *HttpListenerDrainState lds = lookupListenerStateUnlocked(listener);
        int rv = 0;
        foreach hash<auto> i in (connections.pairIterator()) {
            hash<HttpActiveConnectionInfo> ci = i.value;
            if (ci.listener == listener || (lds && stateOfEntryUnlocked(i.key, ci) === lds)) {
                ++rv;
            }
        }
        return rv;
    }
    #! @endcond

    #! Returns the registration of a listener (a TCP listener, or the UDP socket or the HttpListenerInterface of a
    #! QUIC listener); the lock must be held
    private *hash<HttpListenerInfo> resolveListenerUnlocked(Socket listener, *reference<string> lhash) {
        return resolveListenerHashUnlocked(get_object_unique_hash(listener), \lhash);
    }

    #! Returns the registration of a listener by its hash (that of a TCP listener, or of the UDP socket or the
    #! HttpListenerInterface of a QUIC listener); the lock must be held
    private *hash<HttpListenerInfo> resolveListenerHashUnlocked(string lh, *reference<string> lhash) {
        *hash<HttpListenerInfo> linfo = listeners{lh};
        if (!linfo && quic_listener_hash_by_http_listener.hasKey(lh)) {
            lh = quic_listener_hash_by_http_listener{lh};
            linfo = listeners{lh};
        }
        lhash = lh;
        return linfo;
    }

    #! Removes a listener
    /** @param listener the listener to remove
    */
    removeListener(Socket listener) {
        removeListenerIntern(get_object_unique_hash(listener), listener);
    }

    #! Removes the listener with the given hash
    /** As removeListener(Socket), for a listener that is given by its hash, as for a listener object that was
        deleted, which is no value for its class type (qore#7760, qore#8017)

        @param listener_hash the result of @ref Qore::get_object_unique_hash() for the listener
        (of an HttpListener or another listening socket, or of the UDP socket of an HTTP/3 listener)

        @since HttpServerAsyncIo 1.0
    */
    removeListener(string listener_hash) {
        removeListenerIntern(listener_hash);
    }

    #! Returns @ref True "True" if \a registration is given (not \c 0) and is not the one of the listener
    private:internal static bool isOtherRegistration(*hash<HttpListenerInfo> linfo, int registration) {
        return registration && (!linfo || linfo.registration != registration);
    }

    #! Removes the listener with the given hash
    /** @param listener_hash the hash of the listener
        @param listener the listener object, if the listener was given by it
        @param registration the registration of the listener to remove; \c 0 for the current registration: a listener
        that another thread removed or added again since the caller's decision is left as it is
    */
    private removeListenerIntern(string listener_hash, *Socket listener, int registration = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # the drain token of an HTTP/3 listener that stopped accepting and whose operation has not ended
        *HttpDrainToken h3_token;
        # the token of the server's drain for the listener: its operation is cancelled here, so nothing else releases
        # it, and the drain would wait for its whole timeout (qore#10149)
        *HttpDrainToken server_token;
        list<int> retry_timers = ();
        string lhash = listener_hash;
        string conn_listener_hash = listener_hash;
        *hash<HttpListenerInfo> linfo;
        {
            AutoReadLock al(m_pin);
            linfo = listeners{lhash};
            if (!linfo && quic_listener_hash_by_http_listener.hasKey(listener_hash)) {
                lhash = quic_listener_hash_by_http_listener{listener_hash};
                linfo = listeners{lhash};
            }
            if (isOtherRegistration(linfo, registration)) {
                return;
            }
            # the hash of the listener interface, which may have been deleted (qore#8017)
            if (linfo && linfo.http_listener_hash) {
                conn_listener_hash = linfo.http_listener_hash;
            }
        }

        @debug(logIntern(LoggerLevel::DEBUG, "removeListener: removing listener %s", lhash));
        # the listener is recorded as removed before its connections are taken below, under the lock that a
        # connection is registered with: a connection that is not in that snapshot is submitted after this, and
        # submitConnectionOpIntern() ends it (qore#5991)
        {
            AutoWriteLock al(m_pin);
            if (isOtherRegistration(listeners{lhash}, registration)) {
                return;
            }
            purgeRemovedListeners();
            # a listener object that was deleted is no value (qore#7760), and is not recorded: its connections, which
            # refer to the deleted object, are ended when the controller stops (qore#8017)
            *object removed_listener = linfo ? (linfo.http_listener ?? linfo.listener) : listener;
            if (removed_listener) {
                removed_listeners{conn_listener_hash} := removed_listener;
                have_removed_listeners = True;
            }
        }
        # Cancel accept operations (owned by the listener hash); the listener stops accepting under the lock that
        # serializes the submission of an accept operation, so that none is submitted after the cancel, whether it is
        # a replenishment or the retry of a timer (qore#8029)
        {
            # pinned for the method: see @ref httpasyncio_lock_pin
            Mutex asm_pin = accept_submit_m;
            AutoLock asm_al(asm_pin);
            if (linfo) {
                AutoWriteLock al(m_pin);
                if (isOtherRegistration(listeners{lhash}, registration)) {
                    return;
                }
                if (listeners{lhash}) {
                    stopped_accepting{lhash} = True;
                    # the operation of an HTTP/3 listener can have been replaced since; no other one follows
                    linfo.h3op = listeners{lhash}.h3op;
                }
            }
            controller.cancelByOwner(lhash);
        }

        # Cancel all connection operations on this listener
        # Connection ops use the connection unique hash (uh) as owner,
        # not the listener hash, so cancelByOwner(lhash) doesn't reach them.
        # Match connections by comparing the dispatch listener object identity.
        list<string> conn_keys;
        {
            AutoReadLock al(m_pin);
            if (isOtherRegistration(listeners{lhash}, registration)) {
                return;
            }
            foreach string uh in (keys connections) {
                *HttpServer::HttpListenerInterface li = connections{uh}.listener;
                if (li && get_object_unique_hash(li) == conn_listener_hash) {
                    conn_keys += uh;
                }
            }
        }
        # the requests that still wait for a handler are refused while their connections can tell the clients; the
        # sessions of an HTTP/3 listener have keys that start with that of its entry
        foreach string uh in (conn_keys) {
            places.refuseWaiting(uh);
        }
        if (linfo && linfo.http_version == HttpVersionMode::H3) {
            # an entry whose listener object was deleted is not among them
            places.refuseWaiting(lhash + ":quic:");
        }
        foreach string uh in (conn_keys) {
            try {
                controller.cancelByOwner(uh);
            } catch () {
                # ignore errors for already-cancelled ops
            }
        }
        cancelDelayedResponses(conn_keys);
        # the streams of an HTTP/3 listener share its operation
        notifyH3StreamsEnded(linfo.h3op);

        # a socket that was deleted is no value (qore#7760), and needs no close (qore#8017)
        *Socket h3_sock = linfo ? linfo.listener : NOTHING;
        if (linfo && linfo.http_version == HttpVersionMode::H3 && h3_sock) {
            try {
                h3_sock.close();
            } catch () {
                # ignore errors for already-closed listeners
            }
        }

        {
            AutoWriteLock al(m_pin);
            if (isOtherRegistration(listeners{lhash}, registration)) {
                return;
            }
            if (quic_listener_hash_by_http_listener.hasKey(listener_hash)
                    && quic_listener_hash_by_http_listener{listener_hash} == lhash) {
                remove quic_listener_hash_by_http_listener{listener_hash};
            }
            if (linfo && linfo.http_listener_hash
                    && quic_listener_hash_by_http_listener{linfo.http_listener_hash} == lhash) {
                remove quic_listener_hash_by_http_listener{linfo.http_listener_hash};
            }
            # the drain of the listener has ended (qore#7692)
            if (*HttpListenerDrainState lds = remove listener_states{lhash}) {
                foreach string k in (keys conn_states) {
                    if (conn_states{k} === lds) {
                        remove conn_states{k};
                    }
                }
                if (lds.draining) {
                    lds.draining = False;
                    --listener_drains;
                    draining = server_draining || listener_drains > 0;
                }
                if (lds.h3_token) {
                    h3_token = remove lds.h3_token;
                    --h3_stop_tokens;
                }
            }
            server_token = remove h3_drain_tokens{lhash};
            remove listeners{lhash};
            remove pending_conn_limits{lhash};
            remove accept_counts{lhash};
            remove stopped_accepting{lhash};
            accept_backoff.forget(lhash);
            remove h3_logged_errors{lhash};
            handshake_failures.forget(lhash);
            retry_timers = takeAcceptTimers(lhash);
        }
        cancelAcceptTimers(retry_timers);
        # released outside the lock: their destructors decrement the Counters of the drains
        delete h3_token;
        delete server_token;
        logIntern(LoggerLevel::INFO, "Removed listener %y", lhash);
    }

    #! Updates the SSL certificate and private key for the QUIC paired listener
    #! whose async controller registration was made with the given
    #! HttpListenerInterface as the \c http_listener field.
    /** Used by HttpServer::reloadListenerCertificate() after the TCP-side cert
        reload, to keep the paired QUIC udp_sock in sync.  Without this push,
        every paired QUIC handshake keeps using the original cert/key set at
        addQuicListener() time — which stalls HTTP/3 handshakes for clients that
        follow the advertised Alt-Svc and triggers HTTPCLIENT-NEGOTIATE-TIMEOUT
        on the client side.

        The udp_sock that runs QUIC's TLS 1.3 handshake holds its mutex
        (<tt>priv-&gt;m</tt>) for long stretches during the packet-processing loop, so a
        live <tt>setCertificate()</tt> on it would serialize behind the QUIC server
        poll operation and block the caller for the entire <tt>quic_drain_timeout</tt>
        window.  Instead, this method:
          1. Cancels the in-flight Http3ServerPollOperation (which releases the
             udp_sock mutex)
          2. Updates the cert/key on the udp_sock and in the listeners map
          3. Re-submits a fresh accept op so QUIC keeps accepting with the new
             cert
        The TCP path uses the cheaper @ref reloadListenerCertificate variant —
        TCP accept ops only briefly touch the listener Socket, so a direct
        live-setCertificate works and there's no need to cancel/resubmit.

        @param http_listener the HttpListener wrapper attached to the desired
        QUIC controller entry at registration time
        @param cert the new SSL certificate
        @param key the new SSL private key

        @return @ref True if a matching entry was updated, @ref False otherwise

        @since Qore 3.0.0
    */
    bool reloadListenerCertificateByHttpListener(HttpServer::HttpListenerInterface http_listener,
            *union<SSLCertificate, string, binary> cert, *union<SSLPrivateKey, string, binary> key) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        @assert(http_listener, "http_listener cannot be null");
        @assert(cert && key, "cert and key cannot be null");
        string target_lhash;
        bool staged;
        {
            AutoWriteLock al(m_pin);
            foreach string lhash in (keys listeners) {
                if (listeners{lhash}.http_listener === http_listener) {
                    listeners{lhash}.cert = cert;
                    listeners{lhash}.key = key;
                    listeners{lhash}.h3_cert_reloaded = True;
                    target_lhash = lhash;
                    # Stage the cert/key swap on the H3 server poll op.  The op picks it up
                    # at the top of its next continuePoll() iteration on the I/O thread and
                    # applies setCertificateAndPrivateKey + freeQuicServerSslCtx without
                    # contending with itself for the udp_sock's mutex.  In-flight
                    # QuicSessions hold their own SSL_CTX_up_ref and continue with the cert
                    # they handshook against; new handshakes pick up the new material.
                    # Without an operation (it failed, and the next one is not submitted yet),
                    # the next one is given the new material (see submitQuicAcceptOp()).
                    if (*Http3ServerPollOperation h3op = listeners{lhash}.h3op) {
                        staged = stageH3Certificate(h3op, listeners{lhash});
                    }
                    break;
                }
            }
        }
        if (!target_lhash) {
            return False;
        }
        if (staged) {
            logIntern(LoggerLevel::INFO, "Staged QUIC certificate reload for listener %y", target_lhash);
        } else {
            logIntern(LoggerLevel::INFO, "Reloaded listeners-map certificate for listener %y "
                "(no live H3 op to swap — listener may not be active yet)", target_lhash);
        }
        return True;
    }

    #! Updates the SSL certificate and private key for an already-registered listener
    /** Used by HttpServer::reloadCertificate(): swaps the cert/key references the
        controller hands to every subsequently-submitted accept poll operation, and
        also pushes the new cert/key onto the listener Socket itself (a no-op for TCP
        listeners — HttpListener::reloadCertificate has already done it via the
        Socket inheritance — but required for the QUIC paired listener whose udp_sock
        is owned by the controller and is the actual TLS endpoint for HTTP/3).

        In-flight TCP accept ops keep their current cert/key (each accept op owns its
        own ref); the next replenish picks up the new values via submitAcceptOp().

        @param listener the listener socket to update (must already be registered)
        @param cert the new SSL certificate (SSLCertificate or PEM/DER data)
        @param key the new SSL private key (SSLPrivateKey or PEM/DER data)

        @throw CONTROLLER-RELOAD-CERT-ERROR listener is not registered, was not
        registered with SSL, or controller has been stopped

        @since Qore 3.0.0
    */
    reloadListenerCertificate(Socket listener, *union<SSLCertificate, string, binary> cert,
            *union<SSLPrivateKey, string, binary> key) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        @assert(listener, "listener socket cannot be null");
        @assert(cert && key, "cert and key cannot be null");
        string lhash = get_object_unique_hash(listener);
        AutoWriteLock al(m_pin);
        if (has_been_stopped) {
            throw "CONTROLLER-RELOAD-CERT-ERROR",
                sprintf("cannot reload certificate for listener %s: controller has been stopped", lhash);
        }
        if (!listeners{lhash}) {
            throw "CONTROLLER-RELOAD-CERT-ERROR",
                sprintf("cannot reload certificate: listener %s is not registered", lhash);
        }
        if (!listeners{lhash}.ssl) {
            throw "CONTROLLER-RELOAD-CERT-ERROR",
                sprintf("cannot reload certificate: listener %s is not an SSL listener", lhash);
        }
        listeners{lhash}.cert = cert;
        listeners{lhash}.key = key;
        listeners{lhash}.h3_cert_reloaded = True;
        # Also push onto the listener socket itself.  For TCP listeners the
        # HttpListener Socket has already been updated by
        # HttpListener::reloadCertificate via setCertificateAndPrivateKey; this
        # call is then a redundant-but-cheap re-set.  For QUIC paired listeners
        # the socket here is the udp_sock that does TLS 1.3 inside the QUIC
        # handshake — without this push, every paired QUIC handshake keeps
        # using the original cert/key set at addQuicListener() time.
        if (cert instanceof SSLCertificate) {
            listener.setCertificate(cert);
        }
        if (key instanceof SSLPrivateKey) {
            listener.setPrivateKey(key);
        }
        logIntern(LoggerLevel::INFO, "Reloaded certificate for listener %y", lhash);
    }

    #! Adds a socket back to idle pool for keep-alive
    /** @param sock the socket to monitor
        @param listener the listener object for callbacks
        @param cx connection context
        @param target the target for callbacks
        @param ttl keep-alive timeout
        @param reuse_op optional keep-alive poll operation to reuse
    */
    addIdleConnection(Socket sock, *HttpServer::HttpListenerInterface listener, hash<auto> cx, HttpAsyncTarget target,
            timeout ttl = DefaultIdleTimeout,
            *HttpKeepAlivePollOperation reuse_op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # Guard against race: if the client closed the connection while the handler
        # thread was sending the response, don't re-register a closed socket
        string uh = get_object_unique_hash(sock);
        if (!sock.isOpen()) {
            AutoWriteLock al(m_pin);
            remove connections{uh};
            return;
        }
        # the connection has no request now
        if (cx."log-context" instanceof HttpRequestLogContext) {
            remove cx."log-context";
        }
        hash<HttpActiveConnectionInfo> cinfo;
        {
            AutoWriteLock al(m_pin);
            # a draining server, or a draining listener, closes a connection when it has no request left (qore#7692);
            # a stopped controller keeps none, as no stop would cancel it (qore#8088); a connection whose response was
            # sent by an operation of its own still has its entry, for which a drain waits
            if (stopping || has_been_stopped || (draining && drainsListenerUnlocked(listener))) {
                remove connections{uh};
                try { sock.close(); } catch () {}
                return;
            }
            # Opt 5: reuse existing keep-alive operation to avoid EventLoop remove/add
            *HttpKeepAlivePollOperation ka_op = reuse_op;
            if (ka_op) {
                ka_op.resetForIdle();
            } else {
                ka_op = new HttpKeepAlivePollOperation(sock, ttl);
            }
            auto new_entry1 = <HttpActiveConnectionInfo>{
                "sock": sock,
                "listener": listener,
                "cx": cx,
                "target": target,
                "state": HttpConnectionState::KeepAlive,
                "keep_alive_op": ka_op,
                "ttl": ttl,
                "ssl": cx.ssl ?? False,
            };
            cinfo = putConnUnlocked(uh, new_entry1);
        }

        submitConnectionOp(uh, cinfo);
        logIntern(LoggerLevel::DEBUG, "Added idle connection %y", uh);
    }

    #! Closes a connection whose response could not be sent
    /** A connection whose response was delayed, or whose operation could not be submitted, has an entry still, for
        which a drain waits
    */
    private:internal closeUnsentConnection(string uh, Socket sock) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            remove connections{uh};
        });
        try { sock.close(); } catch () {}
    }

    #! Registers an HTTP/1.1 WebSocket connection with the async I/O controller
    /** The 101 Switching Protocols response must already have been sent before
        calling this method. The socket transitions directly to WebSocket frame I/O.

        @param sock the WebSocket socket (after upgrade handshake)
        @param poll_op the WebSocket poll operation to drive
        @param target the target for callbacks
        @param listener the listener interface for logging
        @param cx connection context
        @param conn_listener the listener that accepted the connection, if \a listener is another object (the view of
        the listener for its handlers): the connection is drained and closed with this listener (qore#7692)
    */
    registerH1WebSocketConnection(Socket sock, HttpWebSocketPollOperation poll_op,
            HttpAsyncTarget target, *HttpServer::HttpListenerInterface listener, hash<auto> cx,
            *HttpServer::HttpListenerInterface conn_listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        string uh = get_object_unique_hash(sock);
        hash<HttpActiveConnectionInfo> cinfo;
        {
            AutoWriteLock al(m_pin);
            # a stopped controller keeps no WebSocket connection, which no stop would cancel: a request that is handled
            # after the stop (a queued task of the handler pool that its stop runs) has its connection closed
            # (qore#8097)
            if (stopping || has_been_stopped) {
                try { sock.close(); } catch () {}
                # Signal the poll op as completed so the handler thread
                # doesn't block forever in done.waitForZero()
                poll_op.onComplete(<SocketPollResultInfo>{});
                return;
            }
            auto new_entry2 = <HttpActiveConnectionInfo>{
                "sock": sock,
                "listener": listener,
                "cx": cx,
                "target": target,
                "state": HttpConnectionState::WebSocket,
                "stream_op": poll_op,
                "ssl": cx.ssl ?? False,
            };
            # the entry's listener is the listener's view for its handlers: the connection is drained and closed with
            # the listener that accepted it (qore#7692)
            if (conn_listener) {
                if (*HttpListenerDrainState lds = stateOfListenerUnlocked(conn_listener)) {
                    conn_states{uh} = lds;
                }
            }
            cinfo = putConnUnlocked(uh, new_entry2);
        }
        submitConnectionOp(uh, cinfo);
        controller.wakeSocket(sock);
    }

    #! Deregisters an HTTP/1.1 WebSocket connection from the async I/O controller
    /** @param sock the WebSocket socket to deregister
    */
    deregisterH1WebSocketConnection(Socket sock) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        string uh = get_object_unique_hash(sock);
        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
            remove conn_states{uh};
        }
        try {
            controller.cancelAndClose(sock);
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::DEBUG, "Error cancelling WebSocket connection %y: %s", uh,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Gets controller statistics
    hash<auto> getStats() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoReadLock al(m_pin);
        return {
            "listeners": listeners.size(),
            "connections": connections.size(),
            "delayed_responses": delayed_responses.size(),
            "running": !has_been_stopped && controller.running(),
        };
    }

    #! Returns the numbers of the stream registrations of the HTTP/3 listeners' poll operations (for diagnostics)
    /** @return a list of hashes, one for each HTTP/3 listener with a poll operation, as given by
        @ref Qore::Http3ServerPollOperation::getStreamRegistrationInfo() "Http3ServerPollOperation::getStreamRegistrationInfo()",
        which are bounded by the streams in use (qore#7802)

        @since HttpServerAsyncIo 1.0
    */
    list<hash<auto>> getQuicStreamRegistrationInfo() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        list<Http3ServerPollOperation> ops = ();
        {
            AutoReadLock al(m_pin);
            foreach hash<auto> i in (listeners.pairIterator()) {
                if (i.value.h3op) {
                    push ops, i.value.h3op;
                }
            }
        }
        return map $1.getStreamRegistrationInfo(), ops;
    }

    #! Returns the numbers of the stream registrations of the open HTTP/2 connections (for diagnostics)
    /** @return a list of hashes, one for each HTTP/2 connection, as given by
        @ref Http2PollOperation::getStreamRegistrationInfo()

        @since %HttpServerAsyncIo 1.4
    */
    list<hash<string, int>> getHttp2StreamRegistrationInfo() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        list<Http2PollOperation> ops = ();
        {
            AutoReadLock al(m_pin);
            foreach hash<auto> i in (connections.pairIterator()) {
                if (i.value.stream_op instanceof Http2PollOperation) {
                    push ops, cast<Http2PollOperation>(i.value.stream_op);
                }
            }
        }
        return map $1.getStreamRegistrationInfo(), ops;
    }

    #! Returns the total number of operations in all I/O controller caches (useful for testing cleanup)
    /** This method returns the sum of cache sizes across all I/O threads. A non-zero value
        after connections are closed indicates a cache leak (poll operations not properly cancelled).

        @throw PERMISSION-DENIED code that is sandboxed or acts for sandboxed code cannot call this method, which
        counts the operations of every caller of the process-wide controller (see
        @ref sandbox_process_wide_registries)
    */
    int getTotalCacheSize() {
        return controller.getCacheSize();
    }

    #! Submits an accept operation to the controller
    /** @param listener the listening socket; nullable, as handleAcceptResult() passes its own nullable socket
        (qore#8017): a nullable argument for a non-nullable parameter makes the call check its arguments at runtime,
        which costs every accept several thousand instructions; so are the parameters of the operation's constructor
        and of its setCompletionContext().  A socket with no value (deleted after the test of the caller) raises
        \c HTTP-ACCEPT-POLL-ERROR, and no operation is submitted
    */
    private submitAcceptOp(*Socket listener, *HttpAsyncTarget target, bool ssl,
            *union<SSLCertificate, string, binary> cert, *union<SSLPrivateKey, string, binary> key,
            string http_version, string owner, int registration = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        Mutex asm_pin = accept_submit_m;
        # serialized with stopAccepting() and removeListener(): no accept operation is submitted for a listener whose
        # stop or removal has started (qore#7690), nor for a registration that is not the listener's: a listener that
        # was removed and added again under the same hash is not served by work of its earlier registration (qore#8029)
        AutoLock asm_al(asm_pin);
        int seq;
        int ssl_verify_flags = SSL_VERIFY_NONE;
        bool ssl_accept_all_certs = True;
        int cnt_before;
        int cnt_after;
        {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> li = listeners{owner};
            if (!li || stopped_accepting{owner} || (registration && li.registration != registration)) {
                return;
            }
            registration = li.registration;
            seq = ++accept_seq;
            cnt_before = accept_counts{owner} ?? 0;
            accept_counts{owner} = cnt_before + 1;
            cnt_after = accept_counts{owner};
            # Get SSL params from listener info for consistent handshake behavior
            # (refresh cert/key on every submit so reloadListenerCertificate is honoured
            # without having to cancel in-flight ops or re-add the listener)
            if (listeners{owner}) {
                ssl_verify_flags = listeners{owner}.ssl_verify_flags;
                ssl_accept_all_certs = listeners{owner}.ssl_accept_all_certs;
                if (ssl) {
                    cert = listeners{owner}.cert;
                    key = listeners{owner}.key;
                }
            }
        }
        on_error defer_thread_cancel(sub () {
            AutoWriteLock al(m_pin);
            int cnt = accept_counts{owner} ?? 0;
            if (cnt > 0) {
                accept_counts{owner} = cnt - 1;
            }
        });
        string op_key = sprintf("accept:%s:%d", owner, seq);

        # Get the effective HTTP version - respect global HTTP/2 mode at runtime
        string eff_http_version = getEffectiveHttpVersion(http_version);

        HttpAcceptPollOperation op(listener, ssl, cert, key, ssl_verify_flags,
            ssl_accept_all_certs, eff_http_version, False);

        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO,
                    "submitAcceptOp: key=%s listener=%s ssl=%y http_version=%s",
                    op_key, owner, ssl, eff_http_version);
            }
        }

        op.setCompletionContext(self, listener, target, http_version, owner, registration);
        controller.submit(<SocketPollOperationInfo>{
            "sock": listener,
            "spop": op,
            "key": op_key,
            "owner": owner,
            # no timeout for accepts: the operation accepts the TCP connection only (do_ssl_handshake = False); the
            # TLS handshake runs in an operation of its own with the io_operation_timeout deadline (see
            # handleAcceptResult()), so a peer that does not complete it holds no accept operation (qore#9470)
            "to": -1s,
        });
    }

    #! Handles the result of a completed accept poll operation
    /** Called by the onComplete callback of @ref HttpAcceptPollOperation when a new client
        connection has been accepted (or the accept failed). This method:
        -# Decrements the outstanding accept count for the listener
        -# If the operation was canceled (shutdown in progress), returns immediately
        -# Replenishes the accept operation pool so the listener stays ready for new connections, unless the accept
           failed because the listener's socket is not open: it can accept no connection then, and an accept that
           is submitted again fails at once, which would make a loop that takes the callback dispatcher's workers
           from the other operations of the process (qore#7011)
        -# On accept error, logs the error and returns
        -# On success, retrieves the accepted socket and delegates to @ref handleAcceptComplete()
           for SSL handshake, HTTP/2 negotiation, and connection tracking

        @param result the poll result containing the accepted socket or error information
        @param listener the listener socket that accepted the connection; a socket that was deleted (by the code of
        its owner, for example) is no value for its class type (qore#7760), and it accepts no connection: the
        listener stops accepting (see stopAccepting()), which is logged once, and a connection that was accepted is
        closed (qore#8017); so does an accept that fails with \c OBJECT-ALREADY-DELETED, as for a socket whose
        deletion is in progress
        @param target the async target for dispatching HTTP events; a target that was deleted (by a handler's code,
        for example) is no value for its class type (qore#7760), and it serves no connection: the accepted connection
        is closed, and the listener stops accepting (see stopAccepting()), which is logged once (qore#8011)
        @param ssl whether the listener requires SSL/TLS
        @param cert the SSL certificate for the listener (if SSL)
        @param key the SSL private key for the listener (if SSL)
        @param http_version the HTTP version for the listener (e.g. \c "1.1", \c "2")
        @param owner the listener owner key used for tracking accept counts

        @note This method runs on an async callback dispatcher worker and must not block.
    */
    handleAcceptResult(hash<SocketPollResultInfo> result, *Socket listener,
            *HttpAsyncTarget target, bool ssl, *union<SSLCertificate, string, binary> cert,
            *union<SSLPrivateKey, string, binary> key,
            string http_version, string owner, int registration = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # a deleted target can serve no connection: the listener accepts no more (qore#8011); tested first, while
        # the parameter needs no reload, with the handling in a method of its own, out of the path of every accept
        if (!target) {
            endAcceptOfDeletedTarget(result, owner, registration);
            return;
        }

        # The registration of the listener that the result is for is decided first, under the lock that all of the
        # handling of the result takes: the result of an operation of an earlier registration of the listener, which
        # was removed and added again under the same hash, is not the current listener's (stale), so it decrements the
        # count of no operation of the current registration and leaves no state; a result that names no registration
        # (0, from a caller that does not give one) is for the current registration, which is then the one that its
        # retry carries
        bool stale = False;
        # the configuration of the listener registration that the result is for, taken in the same critical section
        # that decides the match, so that the connection is handed off with that registration's configuration
        *hash<HttpListenerInfo> matched;

        # Replenish: submit a new accept operation (outside the lock to avoid deadlock,
        # since submitAcceptOp() also acquires m)
        bool do_replenish = False;
        bool has_listener;
        int cnt_check;
        # the time to wait before the accept operation is submitted again: an accept error on a listener that is still
        # open can recur at once (EMFILE, ENFILE), and an accept operation submitted again at once would keep a worker
        # of the callback dispatcher busy, so every error but the first of a series is retried after a delay that
        # doubles (qore#8029)
        int retry_delay = 0;
        bool backoff_started = False;
        bool backoff_ended = False;
        # an operation that accepted a connection that then failed (its setup, for example) failed for that
        # connection, not for the listener, whatever the error (qore#9470)
        bool connection_failed = exists result.ex && result.spop instanceof HttpAcceptPollOperationBase
            && cast<HttpAcceptPollOperationBase>(result.spop).connectionAccepted();
        {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> li = listeners{owner};
            if (li) {
                if (registration && li.registration != registration) {
                    stale = True;
                } else {
                    registration = li.registration;
                    matched = li;
                }
            }
            # Decrement accept count
            if (!stale) {
                int cnt_before = accept_counts{owner} ?? 0;
                if (cnt_before > 0) {
                    accept_counts{owner} = cnt_before - 1;
                }
            }
            has_listener = li && !stale;
            if (result.canceled) {
                return;
            }
            # a series of errors is recorded only for a listener that is registered and accepts connections: the
            # result of a listener that was removed, or has stopped accepting or is draining with its server, leaves
            # no state behind
            if (has_listener && !server_draining && !stopped_accepting{owner}) {
                if (result.ex) {
                    # an operation that accepted a connection that then failed (its TLS handshake, for example)
                    # failed for that connection, not for the listener, whatever the error: the failures of
                    # connections that peers control do not delay the listener's accepts (qore#9470); the connection
                    # is not handed off, as the exception is handled below
                    retry_delay = accept_backoff.recordFailure(owner, connection_failed, \backoff_ended);
                    backoff_started = retry_delay > 0 && accept_backoff.getErrors(owner) == 2;
                } else {
                    backoff_ended = accept_backoff.success(owner);
                }
            }
            cnt_check = accept_counts{owner} ?? 0;
            # a draining server, and a listener whose stop has started, accepts no new connections (qore#7690)
            if (has_listener && !server_draining && !stopped_accepting{owner}) {
                if (cnt_check < DefaultAcceptOps) {
                    do_replenish = True;
                }
            }
        }

        # a deleted listening socket accepts no connection (qore#8017); a socket whose deletion is in progress is no
        # value only once it has ended, and its accept fails with OBJECT-ALREADY-DELETED first; a deleted target was
        # handled above (qore#8011).  Decided after the registration match, the count and the cancellation above, as
        # for a live listener, and only for the registration that the result matched, which the stop claims again
        # (qore#8199): the result of an earlier registration (stale), or of a listener that has no entry, does not stop
        # the current one's accepts, and its connection is closed below
        if (has_listener && (!listener || (result.ex && result.ex.err == "OBJECT-ALREADY-DELETED"))) {
            refuseAcceptOfDeletedObject(result, owner, "listening socket", registration);
            return;
        }
        # the failed accept of a deleted listening socket here has no entry (the result of a registered listener
        # returned above): it failed after the listener's entry was removed (by removeListener() or the stop of the
        # controller, after the operation completed and before its completion ran) or for an earlier registration
        # (stale), and would have been canceled by the removal: it ends as a canceled one, and is no accept error of a
        # listener
        if (result.ex && (!listener || result.ex.err == "OBJECT-ALREADY-DELETED")) {
            endAcceptOfRemovedListener(owner);
            return;
        }

        # an accept that failed on a listening socket that is not open is not submitted again: it would fail at once,
        # in a loop (qore#7011).  Decided after the path of a deleted listening socket above, which takes a socket that
        # is no value and an accept that failed with OBJECT-ALREADY-DELETED (qore#8199).  A socket whose deletion is in
        # progress has given up its private data, so its isOpen() raises OBJECT-ALREADY-DELETED: it is a deleted
        # socket, whose accepts end as above, or end as canceled for a listener without an entry
        if (result.ex && listener) {
            bool open;
            try {
                open = listener.isOpen();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
                if (has_listener) {
                    refuseAcceptOfDeletedObject(result, owner, "listening socket", registration);
                } else {
                    endAcceptOfRemovedListener(owner);
                }
                return;
            }
            if (!open) {
                logIntern(LoggerLevel::ERROR, "the listener socket of owner=%s is not open: it accepts no "
                    "connections: %s", owner, log_get_masked_exception_summary(result.ex));
                # the listener's accepts are stopped, so that it does not stay registered while it accepts nothing
                # (qore#8666); the result of an earlier registration, or of a listener without an entry, stops nothing
                if (has_listener) {
                    stopAcceptingOfClosedSocket(owner, registration);
                }
                return;
            }
        }

        if (do_replenish) {
            try {
                if (retry_delay > 0) {
                    submitAcceptOpLater(listener, target, ssl, cert, key, http_version, owner, registration,
                        retry_delay);
                } else {
                    submitAcceptOp(listener, target, ssl, cert, key, http_version, owner, registration);
                }
            } catch (hash<ExceptionInfo> ex) {
                # a socket deleted by then stops the listener's accepts (qore#8017), and so does another error
                # (qore#8699), which is logged: a logger that fails must not keep the accepted connection from being
                # handled below (qore#8029)
                endFailedAcceptReplenish(ex, owner, listener, registration);
            }
        } else {
            logIntern(LoggerLevel::WARN, "NOT REPLENISHING accept for owner=%s (has_listener=%y cnt=%d)",
                owner, has_listener, cnt_check);
        }
        # the messages about a series of errors come after the replenishment, and a logger that fails does not
        # keep the accept operation from being submitted or the result from being handled
        if (backoff_started) {
            logIntern(LoggerLevel::WARN, "Accept errors in a row on listener %y (%s): accepting again "
                "after a delay that grows up to %d ms", owner, log_get_masked_exception_summary(result.ex),
                HttpAcceptErrorBackoff::MaxDelay.durationMilliseconds());
        }
        if (backoff_ended) {
            logIntern(LoggerLevel::INFO, "Listener %y accepts connections again, ending backoff", owner);
        }

        if (result.ex) {
            # the failure of an accepted connection is caused by its peer, and is no error of the listener
            if (connection_failed) {
                logIntern(LoggerLevel::INFO, "Connection setup error on listener %y: %s", owner,
                    log_get_masked_exception_summary(result.ex));
            } else {
                logIntern(LoggerLevel::WARN, "Accept error: %s", log_get_masked_exception_summary(result.ex));
            }
            return;
        }

        hash<auto> output = result.spop.getOutput();
        if (stale) {
            # the connection was accepted by an operation of an earlier registration of the listener, which was
            # removed and added again under the same hash: it is not served with either registration's
            # configuration, the socket is closed
            try {
                Socket conn = output.sock;
                conn.close();
            } catch (hash<ExceptionInfo> ex) {
            }
            logIntern(LoggerLevel::DEBUG, "closed a connection accepted for an earlier registration of listener "
                "%y", owner);
            return;
        }
        # Use the stored listener info of the registration that the result matched, to preserve all configuration
        # (SSL verify flags, etc.); the match is enforced again when the connection is published
        *hash<HttpListenerInfo> linfo = matched;
        if (!linfo) {
            # no listener entry holds the key: the listener was removed (or never registered with this controller), and
            # the guarantee of its removal is that no connection is served for it after it.  The connection is
            # closed: a partial configuration made from the parameters of the operation lacks the dispatch listener
            # and the stored configuration, and the checks that decide a removal could not apply to it (qore#8029,
            # qore#5991, qore#7692); a completion that removeListener() did not cancel still owns its
            # accepted socket (qore#8199)
            try {
                Socket conn = output.sock;
                conn.close();
            } catch (hash<ExceptionInfo> ex) {
            }
            logIntern(LoggerLevel::DEBUG, "closed a connection accepted for listener %y, which has no entry",
                owner);
            return;
        }
        handleAcceptComplete(linfo, output, owner);
    }

    #! Handles the failure of the submission of an accept operation that replaces a completed one
    /** A listening socket that was deleted after the test of handleAcceptResult() or of the timer of a delayed accept
        (see submitAcceptOpLater()) (qore#8017) stops the listener's accepts, also if this was its last accept
        operation.  A socket that has no value now stops the accepts whatever the error: a socket deleted after the
        operation's test of it is no value for the parameters that take it next, and their argument check raises
        another error.  Another error stops the listener's accepts too (see stopAcceptingOfFailedSubmission(),
        qore#8699).  A method of its own, so that its code is out of the path of every accept

        @param ex the error of the submission
        @param owner the hash that the listener is registered with
        @param listener the listening socket of the submission
        @param registration the registration of the listener that the submission was for (see stopAcceptingOfDeleted())
    */
    private:internal endFailedAcceptReplenish(hash<ExceptionInfo> ex, string owner, *Socket listener,
            int registration = 0) {
        if (!listener || ex.err == "HTTP-ACCEPT-POLL-ERROR" || ex.err == "OBJECT-ALREADY-DELETED") {
            stopAcceptingOfDeleted(owner, "listening socket", registration);
        } else {
            stopAcceptingOfFailedSubmission(owner, ex, registration);
        }
    }

    #! Stops the accepts of a listener whose accept operation could not be submitted again, and logs it (qore#8699)
    /** The submission of an accept operation fails for a cause that a later submission does not remove (the async I/O
        controller was stopped or was created in another process, the listening socket cannot be made non-blocking):
        a listener whose completed accept operations are not replaced would accept no more connections once its last
        one has completed, while it stays registered.  Its accepts are stopped at the first failure instead (see
        stopAcceptingIntern()), and the listener is told (see notifyStoppedAccepting()), so that the HttpServer that
        owns it stops it and no longer lists it.  The failure is logged as an error; a failure for a registration that
        is no longer the listener's, or for a listener that stopped accepting already, stops nothing and is only logged.
        Raises no exception.

        @param owner the hash that the listener is registered with
        @param ex the error of the submission
        @param registration the registration of the listener that the submission was for; \c 0 for the current
        registration
    */
    private:internal stopAcceptingOfFailedSubmission(string owner, hash<ExceptionInfo> ex, int registration) {
        bool stopped;
        try {
            stopped = stopAcceptingIntern(owner, registration);
        } catch (hash<ExceptionInfo> ex1) {
            logIntern(LoggerLevel::ERROR, "FAILED to submit accept op for owner=%s (%s), and the listener's "
                "accepts cannot be stopped: %s", owner, log_get_masked_exception_summary(ex),
                    log_get_masked_exception_summary(ex1));
        }
        if (stopped) {
            logIntern(LoggerLevel::ERROR, "FAILED to submit accept op for owner=%s: %s: the listener accepts "
                "no new connections", owner, log_get_masked_exception_summary(ex));
            notifyStoppedAccepting(owner, sprintf("its accept operation could not be submitted: %s: %s", ex.err,
                ex.desc));
        } else {
            logIntern(LoggerLevel::ERROR, "FAILED to submit accept op for owner=%s: %s", owner,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Ends the failed accept of a deleted listening socket whose listener has no entry (see handleAcceptResult())
    /** The operation completed before the listener was removed (by removeListener() or the stop of the controller)
        or added again (a new registration), and its completion ran after: the removal would have canceled it.  It
        stops nothing, as the listener of the result is not registered, and is logged at \c DEBUG level only: it is
        no accept error of a listener

        @param owner the hash that the listener was registered with
    */
    private:internal endAcceptOfRemovedListener(string owner) {
        logIntern(LoggerLevel::DEBUG, "an accept of listener %y failed after the listener was removed: its listening "
            "socket was deleted", owner);
    }

    #! Handles the result of an accept of a listener whose async target was deleted (qore#8011)
    /** As handleAcceptResult() (keep in step): the registration of the listener that the result is for is matched
        under the lock first; the outstanding accept count is decremented only for the current registration, and
        unless the operation was canceled, the accepted connection of the current registration is refused (see
        refuseAcceptOfDeletedObject()).  The result of an operation of an earlier registration of the listener, which
        was removed and added again under the same hash with another target (qore#8199), is not the current
        listener's (stale): it decrements no count, does not stop the current registration's accepts, and its
        accepted connection is closed.  A method of its own, so that its code is out of the path of every accept

        @param result the result of the accept operation
        @param owner the hash that the listener is registered with
        @param registration the registration of the listener that the operation was submitted for; \c 0 for the
        current registration
    */
    private:internal endAcceptOfDeletedTarget(hash<SocketPollResultInfo> result, string owner, int registration) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # True if the result is not the current registration's: of an earlier registration, or of a listener that has
        # no entry (removed, and possibly added again later): such a result decrements no count and stops nothing
        bool stale = False;
        # the registration that the result matched, which the stop claims again (qore#8199)
        int matched;
        {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> li = listeners{owner};
            stale = !li || (registration && li.registration != registration);
            if (!stale) {
                matched = li.registration;
                int cnt = accept_counts{owner} ?? 0;
                if (cnt > 0) {
                    accept_counts{owner} = cnt - 1;
                }
            }
        }
        if (result.canceled) {
            return;
        }
        if (stale) {
            # the connection was accepted by an operation of an earlier registration of the listener: it is not
            # served, and the current registration keeps accepting (see the stale branch of handleAcceptResult())
            if (!result.ex) {
                try {
                    *Socket conn = result.spop.getOutput().sock;
                    if (conn) {
                        conn.close();
                    }
                } catch (hash<ExceptionInfo> ex) {
                }
            }
            logIntern(LoggerLevel::DEBUG, "closed a connection accepted for an earlier registration of listener "
                "%y, whose async target was deleted", owner);
            return;
        }
        refuseAcceptOfDeletedObject(result, owner, "async target", matched);
    }

    #! Refuses a connection that a listener whose async target or listening socket was deleted has accepted
    /** A deleted object is no value for its class type (qore#7760): the listener's connections cannot be served
        (qore#8011), and a deleted listening socket accepts none (qore#8017).  The first such accept stops the
        listener's accepts (see stopAcceptingOfDeleted()), and the accepted connection is closed.  The listener is
        told (see notifyStoppedAccepting()), and the HttpServer that owns it stops it and removes it (qore#8666).
        Raises no exception: the accepted connection is closed also if the stop raises one.

        @param result the result of the accept operation, which was not canceled
        @param owner the hash that the listener is registered with
        @param what what was deleted, for the log message
        @param registration the registration of the listener that the result was matched to (see
        stopAcceptingOfDeleted())
    */
    private:internal refuseAcceptOfDeletedObject(hash<SocketPollResultInfo> result, string owner, string what,
            int registration = 0) {
        # the accepted connection is closed last, also if the stop below raises an exception
        on_exit if (!result.ex) {
            try {
                *Socket sock = result.spop.getOutput().sock;
                if (sock) {
                    sock.close();
                }
            } catch () {
            }
        }
        # the accept that stops the listener closes its listening socket before the accepted connection, so a client
        # that sees its connection closed by it cannot connect to the listener again; an accept that completes at the
        # same time closes its connection at once, while the listening socket may still be open
        stopAcceptingOfDeleted(owner, what, registration);
    }

    #! Stops the accepts of a listener whose async target or listening socket was deleted, and logs it once
    /** Through the stop path of the listener (stopAccepting()): a TCP listener's accept operations are canceled and
        its listening socket is closed, so that a client that connects later is refused at once; an HTTP/3 listener
        refuses new sessions and sends its sessions a \c GOAWAY notice.  Only the call that stops the accepts logs the
        error (qore#8011, qore#8016, qore#8017) and tells the listener (see notifyStoppedAccepting(), qore#8666).
        Raises no exception.

        @param owner the hash that the listener is registered with
        @param what what was deleted, for the log message
        @param registration the registration of the listener that the deleted object belongs to, as decided by the
        caller; \c 0 for the current registration: a listener that was removed and added again since is not stopped
        (qore#8199)
    */
    private:internal stopAcceptingOfDeleted(string owner, string what, int registration = 0) {
        # test hook (a debug build of the library only): the listener can be removed and added again here (qore#8199)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_deleted_stop_hook) {
            try {
                dbg_deleted_stop_hook(self, owner, registration);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        bool stopped;
        try {
            stopped = stopAcceptingIntern(owner, registration);
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::ERROR, "the %s of listener %y was deleted, and its accepts cannot be stopped: "
                "%s", what, owner, log_get_masked_exception_summary(ex));
        }
        if (stopped) {
            logIntern(LoggerLevel::ERROR, "the %s of listener %y was deleted: the listener accepts no new connections",
                what, owner);
            notifyStoppedAccepting(owner, sprintf("its %s was deleted", what));
        }
    }

    #! Stops the accepts of a listener whose listening socket is not open, and logs it once (qore#8666)
    /** An accept on a listening socket that is not open fails at once, and is not submitted again (qore#7011): the
        listener can accept no more, and its accepts are stopped as for a deleted listening socket (see
        stopAcceptingOfDeleted()).  Raises no exception.

        @param owner the hash that the listener is registered with
        @param registration the registration of the listener that the result of the accept was matched to
    */
    private:internal stopAcceptingOfClosedSocket(string owner, int registration) {
        bool stopped;
        try {
            stopped = stopAcceptingIntern(owner, registration);
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::ERROR, "the listening socket of listener %y is not open, and its accepts cannot "
                "be stopped: %s", owner, log_get_masked_exception_summary(ex));
        }
        if (stopped) {
            notifyStoppedAccepting(owner, "its listening socket is not open");
        }
    }

    #! Tells the listener that the controller stopped its accepts on its own (qore#8666)
    /** Called outside the controller's locks after a stop that this controller decided (see stopAcceptingOfDeleted()
        and stopAcceptingOfClosedSocket()), so that the owner of the listener (an HttpServer) stops it and no longer
        lists it (see HttpServer::HttpListenerInterface::controllerStoppedAccepting()).  A listener that was deleted,
        or that is no longer registered, is not told.  Raises no exception: an error is logged.

        @param owner the hash that the listener is registered with
        @param reason why the accepts were stopped, for the listener's log
    */
    private:internal notifyStoppedAccepting(string owner, string reason) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        try {
            *hash<HttpListenerInfo> linfo;
            {
                AutoReadLock al(m_pin);
                linfo = listeners{owner};
            }
            # a deleted listener is no value for the parameter's class type (qore#7760)
            tellStoppedAccepting(linfo.http_listener, reason);
        } catch (hash<ExceptionInfo> ex) {
            # a listener whose deletion is in progress is stopped by its owner
            if (ex.err == "OBJECT-ALREADY-DELETED") {
                return;
            }
            logIntern(LoggerLevel::ERROR, "listener %y could not be told that its accepts were stopped: %s: %s",
                owner, get_ex_pos(ex), log_get_masked_exception_summary(ex));
        }
    }

    #! Tells a listener that the controller stopped its accepts on its own (see notifyStoppedAccepting())
    /** @param l the listener; one that was deleted is no value for the parameter's class type (qore#7760), and is not
        told
        @param reason why the accepts were stopped
    */
    private:internal static tellStoppedAccepting(*HttpServer::HttpListenerInterface l, string reason) {
        if (l) {
            l.controllerStoppedAccepting(reason);
        }
    }

    #! @cond nodoc
    #! Stops the accepts of an HTTP/3 listener whose async target was deleted, and logs it once (qore#8016)
    /** Internal: only called by the target that takes the deleted target's place (Priv::DeletedTargetRefusal) when
        the listener has a request: the listener refuses new sessions and sends its sessions a \c GOAWAY notice (see
        stopAcceptingOfDeleted()).  Raises no exception.

        @param owner the hash that the listener is registered with
    */
    stopAcceptingOfDeletedQuicTarget(string owner) {
        stopAcceptingOfDeleted(owner, "async target");
    }
    #! @endcond

    private hash<auto> getUnknownConnectionContext() {
        # Keep the outer hash wide enough to add non-hash values such as peer-info-future.
        return cast<hash>({
            "peer": {"address": "unknown", "address_desc": "unknown", "port": 0},
            "socket": {"address": "unknown", "address_desc": "unknown", "port": 0},
        });
    }

    private:internal *Future startPeerInfoFuture(hash<auto> peer_info) {
        # a reverse lookup costs a resolver channel and a query for every connection: only if asked for
        if (!pool_opts.peer_hostname_lookup) {
            return NOTHING;
        }
        *string address = peer_info.address;
        if (!address || address == "unknown" || address == "quic") {
            return NOTHING;
        }

        int family = peer_info.family ?? (address =~ /:/ ? AF_INET6 : AF_INET);
        if (family != AF_INET && family != AF_INET6) {
            return NOTHING;
        }

        try {
            # Keep the typed local; direct soft return can otherwise lose the Future value.
            *Future f = getnameinfo_async(address, family, peer_info.port ?? 0);
            return f;
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::DEBUG, "Could not start async reverse DNS for %s: %s",
                peer_info.address_desc ?? address, log_get_masked_exception_summary(ex));
        }

        return NOTHING;
    }

    private hash<auto> getAcceptConnectionContext(hash<auto> output, string uh, string phase) {
        *hash<auto> peer_info = output.peer_info;
        *hash<auto> socket_info = output.socket_info;
        if (!peer_info || !socket_info) {
            logIntern(LoggerLevel::DEBUG, "No numeric peer info in accept output for %s connection %s", phase, uh);
            return getUnknownConnectionContext();
        }

        hash<auto> cx = cast<hash>({
            "peer": peer_info,
            "socket": socket_info,
        });

        *Future peer_info_future = startPeerInfoFuture(peer_info);
        if (exists peer_info_future) {
            cx{"peer-info-future"} = peer_info_future;
        }

        return cx;
    }

    private hash<auto> getActiveConnectionContext(string uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoReadLock al(m_pin);
        *hash<HttpActiveConnectionInfo> cinfo = connections{uh};
        return cinfo ? cinfo.cx : getUnknownConnectionContext();
    }

    #! Handles accept completion
    private handleAcceptComplete(hash<HttpListenerInfo> linfo, hash<auto> output, string owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # the connection's socket is the server's: handler code gets it, and sandboxed code may not use it, also when
        # a trusted handler that gets it passes it on; the server does its own I/O on the connection through its alias
        # (qore#7338), which keeps the connection's socket while it exists.  The socket is marked also when the accept
        # runs for sandboxed code (a listener added on behalf of a tenant): setServerOwned() is decided by the code
        # that calls it; it returns False only for the code of a sandboxed Program, and the socket is then used itself
        Socket sock;
        {
            Socket conn = output.sock;
            sock = conn.setServerOwned() ? conn.getServerAlias() : conn;
        }
        string uh = get_object_unique_hash(sock);
        # Ensure the accepted socket is closed on any unexpected exception.
        # Log first: closing here sends a FIN to a client that is typically still in
        # its TLS handshake, which surfaces on the client as an opaque
        # "SOCKET-SSL-ERROR ... the SSL_connect() call could not be completed" with
        # nothing on the server side to explain it.  Without this the whole
        # accept → handshake → registration window is silent on failure.
        on_error {
            logIntern(LoggerLevel::ERROR, "closing accepted connection %s: pre-handshake setup failed: "
                "%s", uh, log_get_masked_exception_summary($1));
            try { sock.close(); } catch () {}
        }

        # Check stopping flag — reject new connections during shutdown; a connection accepted when a drain starts is
        # served (its requests are answered with Connection: close), as the drain closed the listening socket after it;
        # a connection accepted by a listener whose stop has started is closed as well (qore#7690)
        {
            AutoReadLock al(m_pin);
            if (stopping || stopped_accepting{owner}) {
                try { sock.close(); } catch () {}
                return;
            }
        }

        # Enforce per-listener connection limit before TLS handshake or protocol setup;
        # over-limit TCP connections are closed immediately with no HTTP 503 response, and
        # refusal warnings are rate-limited (60s) outside any controller lock (qore#10346)
        *HttpConnectionSlot conn_slot;
        if (linfo.conn_limit) {
            conn_slot = linfo.conn_limit.tryAcquireTcp();
            if (!conn_slot) {
                try { sock.close(); } catch () {}
                int suppressed = linfo.conn_limit.recordRefusal();
                if (suppressed >= 0) {
                    logConnectionLimitRefused(linfo, owner, suppressed);
                }
                return;
            }
        }

        # test hook (a debug build of the library only): an accept that completes after the listener's stop checked
        # it above (qore#7692)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_accept_hook) {
            callAcceptHook(uh);
        }

        # the size limit of the header of a request, and of the trailer section of a chunked body (qore#6867)
        if (max_header_size > 0) {
            sock.setMaxHeaderSize(max_header_size);
        }

        # Set body size limits on accepted socket before HTTP/2 session setup
        if (linfo.max_request_body_size > 0) {
            sock.setMaxChunkedBodySize(linfo.max_request_body_size);
            sock.setHttp2MaxRequestBodySize(linfo.max_request_body_size);
        }
        # the bounds of the connection's HTTP/2 response bodies, which its session takes when it is created: a body
        # is charged to its client until the client has taken it (qore#7653)
        {
            hash<auto> send_settings = getStreamSendSettings(linfo.http_listener);
            sock.setHttp2InputStreamSendBound(send_settings.stream_send_min_rate,
                send_settings.stream_send_min_rate_window, HttpServer::StreamStallTimeout);
        }

        logIntern(LoggerLevel::DEBUG, "Accept complete: %y (SSL: %y, HTTP/2: %y)", uh, output.ssl, output.is_http2);
        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO,
                    "Accept complete: sock=%s ssl=%y secure=%y http2=%y",
                    uh, output.ssl, output.secure ?? False, output.is_http2);
            }
        }

        if (output.ssl && !(output.secure ?? False)) {
            hash<auto> cx = getAcceptConnectionContext(output, uh, "SSL");

            if (linfo.cert) {
                sock.setCertificate(linfo.cert);
            }
            if (linfo.key) {
                sock.setPrivateKey(linfo.key);
            }
            sock.setSslVerifyMode(linfo.ssl_verify_flags);
            sock.acceptAllCertificates(linfo.ssl_accept_all_certs);
            if (linfo.get_remote_certs) {
                sock.captureRemoteCertificates();
            }

            list<string> alpn;
            if (output.http_version == HttpVersionMode::Auto) {
                alpn = ("h2", "http/1.1");
            } else if (output.http_version == HttpVersionMode::Http20 || output.http_version == "2") {
                alpn = ("h2",);
            } else {
                alpn = ("http/1.1",);
            }
            sock.setAlpnProtocols(alpn);

            SocketPollOperation ssl_op = sock.startPollUpgradeServerToSSL();
            @debug {
                if (accept_trace) {
                    logIntern(LoggerLevel::INFO, "SSL handshake start: sock=%s alpn=%y", uh, alpn);
                }
            }

            # Prepare connection info outside lock
            hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                "sock": sock,
                "conn_slot": conn_slot,
                "listener": linfo.http_listener,
                "cx": cx,
                "target": linfo.target,
                "state": HttpConnectionState::SslHandshake,
                "ssl_op": ssl_op,
                "http_version": output.http_version,
                "is_http2": False,
                "ssl": False,
            };
            hash<HttpActiveConnectionInfo> cinfo;
            {
                AutoWriteLock al(m_pin);
                # not for a listener whose connections were closed: the socket is closed (qore#7692); nor for a
                # registration of the listener that is no longer its own (qore#8029)
                if (acceptRegistrationStaleUnlocked(linfo, owner, sock)
                        || (have_removed_listeners && acceptRefusedUnlocked(new_cinfo.listener, sock))) {
                    return;
                }
                cinfo = putConnUnlocked(uh, new_cinfo);
            }

            # Submit SSL handshake operation
            submitSslOp(sock, uh, ssl_op, linfo, output.http_version, owner);
            return;
        }

        # Check if this is an HTTP/2 connection
        if (output.is_http2) {
            hash<auto> cx = getAcceptConnectionContext(output, uh, "h2c");

            Http2PollOperation h2op(sock, True);

            hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                "sock": sock,
                "conn_slot": conn_slot,
                "listener": linfo.http_listener,
                "cx": cx,
                "target": linfo.target,
                "state": HttpConnectionState::Http2,
                "stream_op": h2op,
                "is_http2": True,
                "ssl": output.secure ?? False,
            };
            hash<HttpActiveConnectionInfo> cinfo;
            # set if the drain had started when the connection was registered
            bool drain_new;
            {
                AutoWriteLock al(m_pin);
                # not for a listener whose connections were closed: the socket is closed (qore#7692); nor for a
                # registration of the listener that is no longer its own (qore#8029)
                if (acceptRegistrationStaleUnlocked(linfo, owner, sock)
                        || (have_removed_listeners && acceptRefusedUnlocked(new_cinfo.listener, sock))) {
                    return;
                }
                cinfo = putConnUnlocked(uh, new_cinfo);
                drain_new = draining && drainsListenerUnlocked(new_cinfo.listener);
            }

            logIntern(LoggerLevel::DEBUG, "Starting HTTP/2 connection handling for %y", uh);
            submitConnectionOp(uh, cinfo);
            # a connection set up while the server drains is drained as well (it raced startDrain())
            if (drain_new) {
                startH2Drain(h2op);
            }
            return;
        }

        # HTTP/1.x path (no SSL)
        hash<auto> cx = getAcceptConnectionContext(output, uh, "HTTP/1.x");

        hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
            "sock": sock,
            "conn_slot": conn_slot,
            "listener": linfo.http_listener,
            "cx": cx,
            "target": linfo.target,
            "state": HttpConnectionState::ReadHeader,
            "http_version": output.http_version,
            "is_http2": False,
            "ssl": output.secure ?? False,
        };
        if (sock.hasHttpFastRoutes()) {
            # the listener has fast routes: the first request is read by the fused idle + read header operation,
            # which answers a request that a route qualifies for on the I/O thread (no handler hand-off), and
            # completes with the parsed header for every other request, as the ReadHeader operation does; the wait
            # for the first request is the time that the ReadHeader operation had
            timeout first_request_wait = io_operation_timeout;
            new_cinfo.state = HttpConnectionState::SendAndReadHeader;
            new_cinfo.stream_op = sock.startPollIdleAndReadHttpHeader(first_request_wait);
            new_cinfo.ttl = first_request_wait;
        }
        hash<HttpActiveConnectionInfo> cinfo;
        # set if the drain had started when the connection was registered: the drain's snapshot of the connections
        # did not have it (qore#7438)
        bool drain_new;
        {
            AutoWriteLock al(m_pin);
            # not for a listener whose connections were closed: the socket is closed (qore#7692); nor for a
            # registration of the listener that is no longer its own (qore#8029)
            if (acceptRegistrationStaleUnlocked(linfo, owner, sock)
                    || (have_removed_listeners && acceptRefusedUnlocked(new_cinfo.listener, sock))) {
                return;
            }
            cinfo = putConnUnlocked(uh, new_cinfo);
            drain_new = draining && drainsListenerUnlocked(new_cinfo.listener);
        }

        logIntern(LoggerLevel::DEBUG, "Starting HTTP/1.x header reading for %y", uh);
        submitConnectionOp(uh, cinfo);
        if (drain_new) {
            drainNewH1Connection(sock, uh);
        }
    }

    #! Refuses the registration of an accepted connection unless the registration of the listener that its accept
    #! operation was matched with is still the one that holds the key
    /** The listener was removed (no entry holds the key), or removed and added again under the same hash (another
        registration holds it), after the result matched it: the connection is served with the configuration of no
        registration that exists, so the socket is closed (qore#8029).  The lock must be held, so that the match
        and the publication of the connection are one step with the removal.

        The entry is found by the key that the accept operation was submitted with, not by the listening socket,
        which can have been deleted meanwhile (a deleted object is no value, qore#7760): a listener whose listening
        socket was deleted during TLS setup is still the current registration, and its accepts are stopped when the
        handshake is submitted (see submitSslOp(), qore#8199)

        @param linfo the configuration of the listener registration that the result matched
        @param owner the hash that the listener is registered with
        @param sock the accepted connection's socket, closed if the registration is stale
    */
    private bool acceptRegistrationStaleUnlocked(hash<HttpListenerInfo> linfo, string owner, Socket sock) {
        *hash<HttpListenerInfo> cur = listeners{owner};
        if (cur && cur.registration == linfo.registration) {
            return False;
        }
        try { sock.close(); } catch () {}
        return True;
    }

    #! Refuses the registration of an accepted connection whose listener's connections were closed: the socket is
    #! closed (qore#7692); the lock must be held; only called while #have_removed_listeners is set
    private bool acceptRefusedUnlocked(*HttpServer::HttpListenerInterface listener, Socket sock) {
        if (!listenerClosedUnlocked(listener)) {
            return False;
        }
        try { sock.close(); } catch () {}
        return True;
    }

    #! Calls the test hook of accept completions (see dbgSetAcceptHook()); an exception that it raises is ignored
    private callAcceptHook(string uh) {
        try {
            dbg_accept_hook(self, uh);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Calls the test hook of connection updates (see dbgSetConnectionUpdateHook()); an exception that it raises is
    #! ignored
    private:internal callConnectionUpdateHook(string point, string uh) {
        try {
            dbg_conn_update_hook(self, point, uh);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Calls the test hook of HTTP/3 targets (see dbgSetH3TargetHook()); an exception that it raises is ignored
    private:internal callH3TargetHook(string point, string owner) {
        try {
            dbg_h3_target_hook(self, point, owner);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Returns @ref True if a connection of the given listener drains (see drainsConnUnlocked()); the lock must be held;
    #! only called while #draining is set
    private bool drainsListenerUnlocked(*HttpServer::HttpListenerInterface listener) {
        return server_draining || drainsConnUnlocked(stateOfListenerUnlocked(listener));
    }

    #! Refuses the registration of a connection whose entry is gone (the controller stopped) or whose listener's
    #! connections were closed: the socket is closed (qore#7692); the lock must be held; only called while
    #! #have_removed_listeners is set, so that the request path pays only that test
    private bool connectionRefusedUnlocked(string uh, Socket sock) {
        *hash<HttpActiveConnectionInfo> ci = connections{uh};
        if (ci && !(stateOfEntryUnlocked(uh, ci) && stateOfEntryUnlocked(uh, ci).closed)) {
            return False;
        }
        try { sock.close(); } catch () {}
        return True;
    }

    #! Returns @ref True if the entry of a connection is gone, as a stop of the controller or the close of its
    #! listener's connections removes it, and closes its socket then (qore#8044); the lock must not be held
    /** Called on the error path of a completion that read the entry before: once the entry is gone, only the
        completion could register the connection again
    */
    private:internal bool connectionGone(string uh, Socket sock) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        {
            AutoReadLock al(m_pin);
            if (connections.hasKey(uh)) {
                return False;
            }
        }
        try { sock.close(); } catch () {}
        return True;
    }

    #! Refuses the dispatch of an HTTP/1.1 request whose connection's entry is gone (the controller stopped after the
    #! entry was read: qore#8128) or of a listener whose connections were closed (qore#7692): the entry is removed and
    #! the socket is closed; the lock must be held; only called while #have_removed_listeners is set, so that the
    #! request path pays only that test
    /** The entry's key is the socket's unique hash, which is computed here, so that the request path passes nothing
        more than before: only the requests of TCP connections are dispatched with handleHeaderComplete() and
        handleBodyComplete(), the callers; the entry of an HTTP/3 listener, whose socket (the listener's shared UDP
        socket) this would close, has another key, and its requests are dispatched by handleHttp3Request()
    */
    private bool dispatchRefusedUnlocked(*HttpServer::HttpListenerInterface listener, Socket sock) {
        string uh = get_object_unique_hash(sock);
        if (connections.hasKey(uh) && !listenerClosedUnlocked(listener)) {
            return False;
        }
        remove connections{uh};
        try { sock.close(); } catch () {}
        return True;
    }

    #! Returns @ref True if a result that returns its connection to the idle state closes the connection instead: the
    #! server or the connection's listener drains, the listener was removed or its connections closed, or the
    #! controller was stopped (qore#5899, qore#5991, qore#7692, qore#8088); only called while one of these may hold
    private bool closesAfterResult(auto linfo) {
        return has_been_stopped
            || (draining && drainsConn(linfo.listener))
            || (have_removed_listeners && linfo.listener && listenerRemoved(linfo.listener));
    }

    #! Returns the settings of the bound of a listener's streams, for the header info of a request (qore#7280)
    private static hash<auto> getStreamSendSettings(*HttpServer::HttpListenerInterface listener) {
        return {
            "stream_send_min_rate": listener ? listener.getStreamSendMinRate() : HttpServer::DefaultStreamSendMinRate,
            "stream_send_min_rate_window": listener
                ? listener.getStreamSendMinRateWindow()
                : HttpServer::StreamSendBound::DefaultMinRateWindow,
        };
    }

    #! Submits a QUIC accept operation on a UDP listener
    /** @param listener the UDP socket of the listener
        @param target the async target of the listener; nullable, as handleQuicAcceptResult() passes its own nullable
        target, whose call would otherwise check its arguments at runtime; no value, or a target that another thread
        deletes before the operation's completion context is set, is accepted there (qore#8067): the listener's
        requests take the target from the listener's connection entry (see handleHttp3Request())
        @param owner the hash that the listener is registered with
        @param registration the registration of the listener that the operation is for; \c 0 for the current one

        @return the number of the operation (see HttpListenerInfo::h3op_seq), or \c 0 if none was submitted, as the
        listener was removed or stopped accepting, or the controller stops; no drain waits for the listener's
        operation then
    */
    private int submitQuicAcceptOp(Socket listener, *HttpAsyncTarget target, string owner, int registration = 0) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        Mutex asm_pin = accept_submit_m;
        *HttpServer::HttpListenerInterface http_listener;
        {
            AutoReadLock al(m_pin);
            http_listener = listeners{owner}.http_listener;
        }
        # the listener's code is not called with the lock below held
        hash<auto> send_settings = getStreamSendSettings(http_listener);
        int seq;
        {
            # serialized with stopAccepting() and removeListener(): no operation is submitted for a listener whose stop
            # or removal has started (see submitAcceptOp())
            AutoLock asm_al(asm_pin);
            seq = submitQuicAcceptOpIntern(listener, target, owner, registration, send_settings);
        }
        if (seq > 0) {
            logIntern(LoggerLevel::DEBUG, "submitted HTTP/3 operation %d of listener %s", seq, owner);
            return seq;
        }
        if (!seq) {
            endH3Operation(owner);
        }
        return 0;
    }

    #! Submits a QUIC accept operation on a UDP listener; called with \c accept_submit_m held
    /** @return the number of the operation, \c 0 if the listener accepts no more, or \c -1 if the registration is not
        that of the listener any more
    */
    private:internal int submitQuicAcceptOpIntern(Socket listener, *HttpAsyncTarget target, string owner,
            int registration, hash<auto> send_settings) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        int seq;
        # the listener's limit, as for HTTP/1.x and HTTP/2 connections; a controller option applies to listeners
        # registered without one
        int max_request_body_size;
        *HttpConnectionLimit conn_limit;
        {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> li = listeners{owner};
            if (li && registration && li.registration != registration) {
                return -1;
            }
            if (!li || stopping || stopped_accepting{owner}) {
                return 0;
            }
            seq = ++accept_seq;
            max_request_body_size = li.max_request_body_size ?? 0;
            conn_limit = li.conn_limit;
        }
        if (!max_request_body_size) {
            max_request_body_size = pool_opts.max_request_body_size ?? 0;
        }

        # quic_headers_only defaults to True for parity with the H2 server
        # (HttpServerAsyncIo always-on at :1257/1949) and to match enterprise
        # expectations: dispatch the handler on HEADERS so wantsBodyStreaming()
        # handlers receive incremental body reads, large uploads don't buffer
        # the full body in memory before dispatch, and max_request_body_size
        # rejects mid-stream rather than after a full buffer-up.
        # The Phase 1 (commit a66b7d9ee, shutdownStreamReads) and Phase 3
        # (commit af07f1235, closeStreamQueues) shutdown-race fixes are the
        # prerequisites for this flip — without them an in-flight headers-only
        # handler waiting on body data would block HttpServer.stop() for the
        # full body-read timeout in the future graceful-drain or per-stream-
        # cancel scenarios that keep the session alive across an H3 op cancel.
        Http3ServerPollOperation h3op(listener, pool_opts.quic_drain_timeout
            ?? Http3ServerPollOperation::DefaultDrainTimeout,
            pool_opts.quic_headers_only ?? True,
            max_request_body_size);
        # an operation that is not submitted gives up its claim on the socket, which the next one needs, and is not the
        # listener's
        on_error {
            # first: with this operation in the listener's entry, the listener would not get another one
            defer_thread_cancel(sub () {
                AutoWriteLock al(m_pin);
                if (listeners{owner}.h3op === h3op) {
                    remove listeners{owner}.h3op;
                    remove listeners{owner}.h3_conn.stream_op;
                }
            });
            # the error that is being handled is the one to report
            try {
                h3op.abort();
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::DEBUG, "HTTP/3 listener %y: abort: %s", owner,
                    log_get_masked_exception_summary(ex));
            }
        }
        # the bounds of the response bodies of the listener's connections: a body is charged to its client until the
        # client has acknowledged it (qore#7653)
        h3op.setStreamSendBound(send_settings.stream_send_min_rate, send_settings.stream_send_min_rate_window,
            HttpServer::StreamStallTimeout);
        if (conn_limit) {
            conn_limit.attachToHttp3Server(h3op);
        }
        h3op.setCompletionContext(self, listener, target, owner);
        # Record the live h3op on the listener entry so reloadCertificate can
        # reach it without scanning the controller's ops cache.
        {
            AutoWriteLock al(m_pin);
            if (listeners{owner}) {
                listeners{owner}.h3op = h3op;
                listeners{owner}.h3op_seq = seq;
                # the operation of the listener's requests (see handleHttp3Request())
                listeners{owner}.h3_conn.stream_op = h3op;
                # a certificate that was replaced while no operation ran, or while one ran that failed before it took it
                # over
                if (listeners{owner}.h3_cert_reloaded) {
                    stageH3Certificate(h3op, listeners{owner});
                }
            }
        }
        controller.submit(<SocketPollOperationInfo>{
            "sock": listener,
            "spop": h3op,
            "key": sprintf("quic-accept:%s:%d", owner, seq),
            "owner": owner,
            "to": -1s,  # no timeout for QUIC accept
        });
        return seq;
    }

    #! Gives the certificate of an HTTP/3 listener to its operation, which takes it over in the I/O thread
    /** Called with #m held, so that the last certificate given is the current one of the listener; the call only stores
        the objects.

        @return @ref False if the listener's certificate and key are not objects, in which case nothing is done
    */
    private:internal static bool stageH3Certificate(Http3ServerPollOperation h3op, hash<HttpListenerInfo> li) {
        auto cert = li.cert;
        auto key = li.key;
        if (cert instanceof SSLCertificate && key instanceof SSLPrivateKey) {
            h3op.reloadCertificate(cert, key);
            return True;
        }
        return False;
    }

    #! Goes on with a new operation for an HTTP/3 listener after its operation failed
    /** The failed operation gives up its claim on the listener's UDP socket and its sessions, and the threads that wait
        for its streams are woken.  The new operation is submitted at once after the first error of a series, and
        after a delay that grows up to @ref HttpAcceptErrorBackoff::MaxDelay after each further one, so that an error
        that stays keeps no thread busy.  A request that arrives, or an operation that runs for
        @ref HttpAcceptErrorBackoff::MaxDelay, ends a series.  Each cause is logged once in a series.

        From the second error of a series on, the listener's target is told that the listener is not available (see
        @ref HttpAsyncTarget::onHttp3Available()), so that the server does not announce HTTP/3 until the series ends.
        The target's @ref HttpAsyncTarget::onError() is not called, as the socket is the listener's.

        @param owner the hash that the listener is registered with
        @param h3op the operation that failed, or @ref nothing if none could be made
        @param err the error code
        @param desc the description of the error
        @param uh the key of the connection entry of the operation, if it has one
    */
    private handleH3OperationError(string owner, *Http3ServerPollOperation h3op, string err, string desc,
            *string uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *hash<HttpListenerInfo> li;
        int delay;
        bool log_error;
        {
            AutoWriteLock al(m_pin);
            li = listeners{owner};
            # the end of this operation was handled already: a handler thread can submit an operation again after it
            # failed (see resumeMultiplexedReading())
            if (li && li.h3op !== h3op) {
                return;
            }
            if (uh && connections{uh}.stream_op === h3op) {
                remove connections{uh};
            }
            if (li) {
                # the listener has no operation until the next one is submitted
                remove listeners{owner}.h3op;
                remove listeners{owner}.h3_conn.stream_op;
                listeners{owner}.h3op_seq = 0;
                if (!stopping) {
                    delay = accept_backoff.error(owner);
                    string cause = err + ": " + desc;
                    # descriptions that differ each time do not make the list grow without a limit
                    if (!h3_logged_errors{owner}{cause} && h3_logged_errors{owner}.size() < MaxH3LoggedErrors) {
                        log_error = True;
                        h3_logged_errors{owner}{cause} = True;
                    }
                }
            }
        }
        # no error here keeps the listener from its next operation
        if (h3op) {
            # nothing is left to give up if the operation did so itself when it failed
            try {
                h3op.abort();
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::DEBUG, "HTTP/3 listener %y: abort: %s", owner,
                    log_get_masked_exception_summary(ex));
            }
            # the application's code that runs does not keep the listener from its next operation, as it runs on a
            # thread of its own, or here if no thread can be started
            try {
                notifyH3StreamsEnded(h3op);
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "HTTP/3 listener %y: error notifying the streams of the ended "
                    "operation: %s", owner, log_get_masked_exception_summary(ex));
            }
        }
        if (uh) {
            try {
                recordConnectionClose(uh, "h3", "the HTTP/3 listener's operation failed", {"err": err, "desc": desc});
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "HTTP/3 listener %y: error recording the end of the operation: %s",
                    owner, log_get_masked_exception_summary(ex));
            }
            try {
                signalPersistentQueuesForPrefix(uh + ":");
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "HTTP/3 listener %y: error ending the persistent sessions of the ended "
                    "operation: %s", owner, log_get_masked_exception_summary(ex));
            }
        }
        if (!li || stopping) {
            endH3Operation(owner);
            return;
        }
        # a draining listener's operation ends when its sessions are drained (qore#5899), also that of a listener
        # whose stop has started (qore#7690)
        if (endH3AcceptOperation(owner)) {
            logIntern(log_error ? LoggerLevel::ERROR : LoggerLevel::DEBUG, "HTTP/3 listener %y: the operation failed: "
                "%s: %s; its connections have ended, and it is stopping", owner, err, desc);
            return;
        }
        # a listener without an open socket accepts nothing: no operation can be made for it
        *Socket listener = getH3ListenerSocket(li);
        *hash<ExceptionInfo> refusal;
        if (listener) {
            # before the message: the module cleanup at the end of the process cancels the operation and takes no new
            # one and no timer, which is no failure of the listener
            if (delay) {
                # before the timer: a request to the next operation makes the listener available again
                setH3Available(owner, li.registration, False);
                refusal = submitQuicAcceptOpLater(owner, li.registration, delay);
            } else {
                refusal = tryRestartH3Operation(listener, li, owner);
            }
            if (refusal.err == "ASYNC-IO-SHUTDOWN-ERROR") {
                endH3OperationAtShutdown(owner, refusal, sprintf("the operation failed: %s: %s; ", err, desc));
                return;
            }
        }
        # without its timer the listener gets no next operation
        bool ended = !listener || (delay && refusal);
        logIntern(log_error || ended ? LoggerLevel::ERROR : LoggerLevel::DEBUG,
            "HTTP/3 listener %y: the operation failed: %s: "
            "%s; its connections have ended, and it accepts %s", owner, err, desc,
            !listener ? "no more, as its socket is not open"
                : (ended ? sprintf("no more, as the timer for its next operation was refused: %s",
                        log_get_masked_exception_summary(refusal))
                    : (delay ? sprintf("connections again in %d ms", delay) : "connections again now")));
        if (ended) {
            endH3Operation(owner);
            setH3Available(owner, li.registration, False);
            return;
        }
        if (refusal) {
            handleH3OperationError(owner, NOTHING, log_get_masked_exception_code(refusal),
                log_get_masked_exception_desc(refusal));
        }
    }

    #! Ends the operation of an HTTP/3 listener for which the module cleanup takes no new one or no timer
    /** @param owner the hash that the listener is registered with
        @param ex the refusal
        @param cause text about the end of the last operation for the message, if it is not logged otherwise
    */
    private endH3OperationAtShutdown(string owner, hash<ExceptionInfo> ex, string cause = "") {
        logIntern(LoggerLevel::DEBUG, "HTTP/3 listener %y: %sno new operation at the end of the process: %s",
            owner, cause, log_get_masked_exception_summary(ex));
        endH3Operation(owner);
    }

    #! Submits a new operation for an HTTP/3 listener whose operation failed
    /** An error is handled as one of the operation (see handleH3OperationError()), but for the refusal by the module
        cleanup at the end of the process, which ends the listener's operation
    */
    private restartH3Operation(Socket listener, hash<HttpListenerInfo> li, string owner) {
        *hash<ExceptionInfo> ex = tryRestartH3Operation(listener, li, owner);
        if (ex.err == "ASYNC-IO-SHUTDOWN-ERROR") {
            endH3OperationAtShutdown(owner, ex);
        } else if (ex) {
            handleH3OperationError(owner, NOTHING, log_get_masked_exception_code(ex),
                log_get_masked_exception_desc(ex));
        }
    }

    #! Submits a new operation for an HTTP/3 listener whose operation failed
    /** @return the error if the operation could not be submitted
    */
    private *hash<ExceptionInfo> tryRestartH3Operation(Socket listener, hash<HttpListenerInfo> li, string owner) {
        # a target that was deleted is no value for its class type (qore#7760): the operation needs none, and the
        # listener's requests are refused (see handleHttp3Request())
        *HttpAsyncTarget target;
        try {
            target = li.target;
        } catch () {
        }
        int seq;
        try {
            seq = submitQuicAcceptOp(listener, target, owner, li.registration);
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
        if (seq) {
            endH3ErrorsLater(owner, seq);
        }
    }

    #! Submits a new operation for an HTTP/3 listener after a delay, on a timer of the async I/O controller
    /** The timer is one of the listener's accept timers, which its stop and its removal cancel (see
        submitAcceptOpLater()).  No operation runs until then, so a drain that starts meanwhile does not wait for one
        (see markH3OperationEnded())

        @param owner the hash that the listener is registered with
        @param registration the registration of the listener that the operation is for
        @param delay the delay in milliseconds

        @return the error if the timer is refused, as by the module cleanup at the end of the process; the caller then
        ends the listener's operation
    */
    private *hash<ExceptionInfo> submitQuicAcceptOpLater(string owner, int registration, int delay) {
        HttpAsyncSocketIoController ctrl @= self;
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        try {
            AutoWriteLock al(m_pin);
            *hash<HttpListenerInfo> li = listeners{owner};
            if (li && li.registration != registration) {
                return;
            }
            if (li && !stopping && !server_draining && !stopped_accepting{owner}) {
                hash<string, int> timer;
                timer.id = controller.addTimerDelay(delay, sub () {
                    # pinned for the callback: see @ref httpasyncio_lock_pin
                    RWLock ctrl_m_pin = ctrl.m;
                    *hash<HttpListenerInfo> cur;
                    {
                        AutoWriteLock cal(ctrl_m_pin);
                        ctrl.forgetAcceptTimer(owner, timer.id);
                        cur = ctrl.listeners{owner};
                        if (ctrl.stopping || ctrl.server_draining || !cur || cur.registration != registration
                                || ctrl.stopped_accepting{owner}) {
                            return;
                        }
                        # a drain that starts from here on waits for the new operation
                        if (*HttpListenerDrainState lds = ctrl.listener_states{owner}) {
                            lds.h3_op_ended = False;
                        }
                    }
                    *Socket listener = HttpAsyncSocketIoController::getH3ListenerSocket(cur);
                    if (!listener) {
                        ctrl.logIntern(LoggerLevel::ERROR, "HTTP/3 listener %y: accepts no more connections, as its "
                            "socket is not open", owner);
                        ctrl.endH3Operation(owner);
                        return;
                    }
                    ctrl.restartH3Operation(listener, cur, owner);
                }, owner);
                accept_timers{owner}{timer.id.toString()} = True;
                if (*HttpListenerDrainState lds = listener_states{owner}) {
                    lds.h3_op_ended = True;
                }
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
        # a drain or a stop that started meanwhile waits for the operation, which has ended
        endH3Operation(owner);
    }

    #! Ends the series of errors of an HTTP/3 listener if its new operation runs for a while
    /** @param owner the hash that the listener is registered with
        @param seq the number of the operation
    */
    private endH3ErrorsLater(string owner, int seq) {
        HttpAsyncSocketIoController ctrl @= self;
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        try {
            AutoWriteLock al(m_pin);
            if (stopping || listeners{owner}.h3op_seq != seq || stopped_accepting{owner}) {
                return;
            }
            hash<string, int> timer;
            timer.id = controller.addTimerDelay(HttpAcceptErrorBackoff::MaxDelay.durationMilliseconds(), sub () {
                # pinned for the callback: see @ref httpasyncio_lock_pin
                RWLock ctrl_m_pin = ctrl.m;
                int registration;
                {
                    AutoWriteLock cal(ctrl_m_pin);
                    ctrl.forgetAcceptTimer(owner, timer.id);
                    if (ctrl.stopping || ctrl.listeners{owner}.h3op_seq != seq) {
                        return;
                    }
                    registration = ctrl.listeners{owner}.registration;
                    ctrl.endH3Errors(owner);
                }
                ctrl.setH3Available(owner, registration, True);
            }, owner);
            accept_timers{owner}{timer.id.toString()} = True;
        } catch (hash<ExceptionInfo> ex) {
            # the listener goes on without the timer: its series of errors ends with its next request, until which its
            # next error is one of the same series and HTTP/3 is not announced after a delay.  That does not matter
            # when the module cleanup at the end of the process adds no timer
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                logIntern(LoggerLevel::ERROR, "HTTP/3 listener %y: the timer that ends its series of errors was "
                    "refused: %s", owner, log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Ends the series of errors of the operations of an HTTP/3 listener; called with #m held
    private:internal endH3Errors(string owner) {
        remove h3_logged_errors{owner};
        accept_backoff.success(owner);
    }

    #! Returns the socket of an HTTP/3 listener if it is open; a socket that was deleted is not
    private static *Socket getH3ListenerSocket(hash<HttpListenerInfo> li) {
        try {
            *Socket sock = li.listener;
            if (sock && sock.isOpen()) {
                return sock;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "OBJECT-ALREADY-DELETED" && ex.err != "RUNTIME-TYPE-ERROR") {
                rethrow;
            }
        }
        return NOTHING;
    }

    #! Returns @ref True if the given operation is not that of its HTTP/3 listener any more: it failed and was replaced
    private bool isReplacedH3Operation(string owner, Http3ServerPollOperation h3op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoReadLock al(m_pin);
        *hash<HttpListenerInfo> li = listeners{owner};
        return li && li.h3op !== h3op;
    }

    #! Handles the canceled result, without an error, of an HTTP/3 listener's operation
    /** All these operations of a listener have the same key in the async I/O controller, so that a failed operation
        that a handler's thread submits again late (see resumeMultiplexedReading()) replaces the listener's current one.
        The result of an operation that is not the listener's any more is ignored, and the listener goes on with a new
        operation if its current one was canceled.  The socket is the listener's, and is never closed here: the code
        that ends the listener closes it.

        @param h3op the canceled operation
        @param uh the key of the connection entry that the operation ran for, if it ran for a request
    */
    private handleCanceledH3Operation(Http3ServerPollOperation h3op, *string uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *string owner;
        {
            AutoReadLock al(m_pin);
            if (!stopping) {
                foreach hash<auto> i in (listeners.pairIterator()) {
                    if (i.value.h3op === h3op) {
                        owner = i.key;
                        break;
                    }
                }
            }
        }
        # the operation of a listener that is stopped or removed is canceled after the listener has stopped accepting:
        # that is no failure
        if (owner && !stopsAccepting(owner)) {
            handleH3OperationError(owner, h3op, "HTTP3-OPERATION-CANCELED",
                "the operation was canceled while the listener serves connections", uh);
            return;
        }
        logIntern(LoggerLevel::DEBUG, "HTTP/3 operation canceled: %s", uh ?? owner
            ?? "a listener that was stopped or removed");
        # a drain that waits for the operation ends, also if the drain did not cancel it
        if (owner) {
            endH3Operation(owner);
        }
        *hash<HttpActiveConnectionInfo> cinfo;
        {
            AutoWriteLock al(m_pin);
            if (uh && connections{uh}.stream_op === h3op) {
                cinfo = remove connections{uh};
            }
        }
        if (cinfo) {
            endConnectionSseStream(uh, cinfo);
        }
    }

    #! Records whether an HTTP/3 listener is available, and tells its target if that has changed
    /** The target is told of the changes in their order, and always of the last one: one thread at a time tells it, and
        goes on until the target knows the current state.  No lock is held while the target's code runs.

        @param owner the hash that the listener is registered with
        @param registration the registration of the listener
        @param available @ref True if the listener serves connections
    */
    private setH3Available(string owner, int registration, bool available) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        {
            AutoWriteLock al(m_pin);
            if (listeners{owner}.registration != registration) {
                return;
            }
            listeners{owner}.h3_available = available;
            if (listeners{owner}.h3_notifying || listeners{owner}.h3_notified == available) {
                return;
            }
            listeners{owner}.h3_notifying = True;
        }
        while (True) {
            hash<HttpListenerInfo> li;
            {
                AutoWriteLock al(m_pin);
                if (listeners{owner}.registration != registration) {
                    return;
                }
                if (listeners{owner}.h3_notified == listeners{owner}.h3_available) {
                    listeners{owner}.h3_notifying = False;
                    return;
                }
                listeners{owner}.h3_notified = listeners{owner}.h3_available;
                li = listeners{owner};
            }
            try {
                # a target that was deleted is no value for its class type (qore#7760): there is nobody to tell
                if (li.target && li.http_listener) {
                    li.target.onHttp3Available(li.http_listener, li.h3_notified);
                }
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "error in the notification that an HTTP/3 listener is %savailable: "
                    "%s", li.h3_notified ? "" : "not ", log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Handles QUIC accept result
    /** @param result the result of the listener's operation
        @param listener the UDP socket of the listener
        @param target the async target of the listener, which is only given back to the operation when it is
        submitted again: no value, or a target that was deleted (by a handler's code or by another thread, as a
        deleted object is no value for its class type, qore#7760), is accepted there (qore#8067); the listener's
        requests take the target from the listener's connection entry, and refuse a deleted one (see
        handleHttp3Request())
        @param owner the hash that the listener is registered with
        @param h3op the listener's operation
    */
    handleQuicAcceptResult(hash<SocketPollResultInfo> result, Socket listener,
            *HttpAsyncTarget target, string owner, Http3ServerPollOperation h3op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # a canceled result with an error is that of an operation that the async I/O controller refused or could not
        # register, and not of one that was canceled: it is handled as an error below
        if (result.canceled && !result.ex) {
            handleCanceledH3Operation(h3op);
            return;
        }
        # test hook (a debug build of the library only): another thread can delete the target here (qore#8067)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_h3_target_hook) {
            callH3TargetHook("accept", owner);
        }

        # a result of an operation that was replaced
        if (isReplacedH3Operation(owner, h3op)) {
            return;
        }
        # the operation failed: the listener goes on with a new one
        if (result.ex || h3op.hasError()) {
            hash<auto> err = result.ex ?? h3op.getError() ?? {};
            handleH3OperationError(owner, h3op, err.err ? log_get_masked_exception_code(err) : "HTTP3-ERROR",
                log_get_masked_exception_desc(err));
            return;
        }

        if (!h3op.goalReached()) {
            # Not yet ready — resubmit
            {
                AutoReadLock al(m_pin);
                if (stopping || !listeners{owner}) {
                    return;
                }
            }
            # a draining listener's operation ends when its sessions are drained (qore#5899), also that of a listener
            # whose stop has started (qore#7690)
            if (endH3AcceptOperation(owner)) {
                return;
            }
            # its sessions have ended with it: a new one takes its place
            handleH3OperationError(owner, h3op, "HTTP3-ERROR", "the operation ended without a request");
            return;
        }

        # HTTP/3 request is ready — dispatch it
        *hash<auto> request = h3op.getOutput();
        if (!request) {
            # No request yet, continue reading, unless the controller is stopping or the listener was removed: its
            # socket is closed then (qore#5812)
            int seq;
            {
                AutoWriteLock al(m_pin);
                if (stopping || !listeners{owner}) {
                    return;
                }
                seq = ++accept_seq;
            }
            h3op.continueReading();
            h3op.setCompletionContext(self, listener, target, owner);
            controller.submit(<SocketPollOperationInfo>{
                "sock": listener,
                "spop": h3op,
                "key": sprintf("quic-read:%s:%d", owner, seq),
                "owner": owner,
                "to": -1s,
            });
            return;
        }

        # NOTE: Unlike TCP, QUIC uses a single UDP socket for all connections.
        # We do NOT replenish with a new accept op here. The same h3op is
        # re-submitted via handleHttp3Request() → submitConnectionOp() and
        # continues handling the socket. A new accept op would conflict on
        # the non-blocking guard flag.

        # Get listener info
        hash<HttpListenerInfo> linfo;
        {
            AutoReadLock al(m_pin);
            if (!listeners{owner}) {
                return;
            }
            linfo = listeners{owner};
        }

        handleHttp3Request(linfo, h3op, request, listener, owner);
    }

    #! Handles an HTTP/3 request from a QUIC connection
    /** @param linfo the listener
        @param h3op the listener's operation
        @param request the request
        @param listener the UDP socket of the listener
        @param old_uh the key of the listener's entry in \c connections, or the listener's hash for its first request

        The request's connection entry is a copy of the listener's (HttpListenerInfo::h3_conn), with the listener's
        async target, operation and context; the request's own context is given to the target with the request.  A
        target that was deleted (by a handler's code, for example) is no value for its class type
        (qore#7760): a target that refuses the request takes its place, and the listener stops accepting, which is
        logged once (see Priv::DeletedTargetRefusal, qore#8016).  The target is never assigned from a value that
        another thread can delete after it was tested, which raised an exception that ended the listener's operation
        (qore#8067): the copy keeps it as it is, and a target deleted after the test makes its first use, the
        request's preparation, raise an exception, upon which the request is refused and the listener stops accepting
        (see refuseHttp3RequestOfDeletedTarget()); a target deleted after the preparation is handled as before: the
        request fails, and the listener's next request is refused
    */
    private handleHttp3Request(hash<HttpListenerInfo> linfo, Http3ServerPollOperation h3op,
            hash<auto> request, Socket listener, string old_uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        int session_id = request.session_id;
        int stream_id = request.stream_id;

        logIntern(LoggerLevel::DEBUG, "HTTP/3 request ready: session=%d stream=%d %s",
            session_id, stream_id, getLogRequestLine(request.method, request.path));

        # NOTE: h3op is already in STATE_READING — getOutput() atomically
        # transitions from STATE_REQUEST_READY to STATE_READING when it
        # extracts the request.  No separate continueReading() call needed.

        # Submit h3op back to I/O controller for continued reading.
        # Use a socket-level key: there is exactly one h3op per QUIC listener
        # socket, so one connections{} entry suffices.  Handler threads receive
        # their own cinfo copy (Qore hashes are value types), so the shared
        # entry only needs to reflect the h3op's current poll state.
        string base_uh = get_object_unique_hash(listener);
        # The HTTP/3 poll operation is listener-scoped: one shared UDP socket
        # processes packets for all QUIC sessions.  Keep the controller key
        # stable per listener so a later session cannot remove or replace the
        # poll operation for an earlier long-lived stream such as SSE.
        string uh = sprintf("%s:quic", base_uh);
        # Persistent handler queues are still session-scoped so requests from
        # one QUIC client session cannot be routed to another session's
        # dedicated handler thread.
        string persistent_uh = sprintf("%s:%d", uh, session_id);
        # NOTE: cx here is intentionally minimal (just "peer" and "socket").
        # The onHttpRequest handler rebuilds the full context — including
        # "peer-info", "id", "ssl", "listener-id", etc. — via
        # HttpListener::getContextTemplate(info.cx.peer) before calling
        # processNativeRequest().  Error paths in this controller use
        # submitQuicResponse() directly, bypassing cx entirely.
        # Keep the outer hash wide enough to add peer-info-future below.
        hash<auto> cx = cast<hash>({
            "peer": {
                "address": request.peer_address ?? "quic",
                "address_desc": request.peer_address ?? "quic",
                "port": request.peer_port ?? 0,
                "family": (request.peer_address ?? "") =~ /:/ ? AF_INET6 : AF_INET,
                "familystr": (request.peer_address ?? "") =~ /:/ ? "ipv6" : "ipv4",
            },
            "socket": linfo.socket_info ?? {
                "address": "quic",
                "address_desc": "quic",
                "port": 0,
                "family": AF_INET,
                "familystr": "ipv4",
            },
        });
        # the request's entry is the listener's (a copy, which is not changed below): the copy keeps the target as it
        # is, also when another thread has deleted it, while an initialization or an assignment of the entry's target
        # raises an exception for a deleted target, which no test before it can exclude (qore#8067); the target's
        # type is not nullable, so that its calls below (submitToHandlerPool(), for example) do not check it at
        # runtime; a deleted target serves no request: the operation goes on with an entry whose target refuses them
        # (qore#8016)
        hash<HttpActiveConnectionInfo> new_cinfo = linfo.h3_conn.target
            ? linfo.h3_conn
            : getH3ConnectionOfDeletedTarget(linfo.h3_conn, base_uh);
        @assert(new_cinfo.stream_op == h3op, "the listener's entry has another operation");
        # test hook (a debug build of the library only): another thread can delete the target here (qore#8067)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_h3_target_hook) {
            callH3TargetHook("request", base_uh);
        }
        *Future peer_info_future = startPeerInfoFuture(cx.peer);
        if (exists peer_info_future) {
            cx{"peer-info-future"} = peer_info_future;
        }
        # the request gets an object for its log value
        if (log_callback) {
            cx = getRequestContext(cx);
        }
        auto log_context = cx."log-context";

        bool errors_ended;
        {
            AutoWriteLock al(m_pin);
            # First call: old_uh is the listener key (no-op remove); subsequent
            # calls: old_uh == uh (socket-level key is stable across requests)
            if (old_uh != uh) {
                remove connections{old_uh};
            }
            putConnUnlocked(uh, new_cinfo);
            # a request that arrives ends a series of errors of the listener's operation
            if (h3_logged_errors{base_uh}) {
                endH3Errors(base_uh);
                errors_ended = True;
            }
        }
        if (errors_ended) {
            setH3Available(base_uh, linfo.registration, True);
        }
        submitConnectionOp(uh, new_cinfo);

        # Check for RFC 9220 extended CONNECT over HTTP/3 (CONNECT with :protocol)
        bool is_extended_connect = request.method == "CONNECT"
            && request.headers.":protocol".val();
        bool is_websocket_connect = is_extended_connect
            && request.headers.":protocol" == "websocket";
        if (is_extended_connect) {
            logRequest(log_context, LoggerLevel::DEBUG, "HTTP/3 extended CONNECT (%s): session=%d stream=%d %s",
                getLogRequestField(request.headers.":protocol"), session_id, stream_id,
                getLogRequestPath(request.path));
        }

        # Build header hash (same format as HTTP/2)
        # the fields are given under "headers", and at the top level unless the listener turned it off (the accepted
        # socket has the listener's setting), never with the name of a key of the header (qore#6761)
        bool top_level = listener.getHttpFieldsAtTopLevel();
        hash<auto> hdr = http_get_request_header_hash(request.headers, top_level);
        hdr.method = request.method;
        hdr.path = request.path;
        hdr.":authority" = request.authority;
        hdr.":scheme" = request.scheme ?? "https";
        # the Host field is given at the top level only if the fields are given there (qore#6851)
        if (top_level) {
            hdr.host = request.authority;
        }
        # the authority of the request is its Host field, as it is in an HTTP/1.1 request (qore#6761)
        if (!exists hdr.headers.host && exists request.authority) {
            hdr.headers.host = request.authority;
        }
        hdr.http_version = "HTTP/3";

        # Parse accept-encoding header
        *list<string> accept_encoding;
        if (*string ae = http_get_list_field(hdr, "accept-encoding")) {
            accept_encoding = map trim($1.split(";")[0]), ae.split(",");
        }

        # Detect headers-only dispatch
        bool body_streaming = request.hdr && !request.headers_end_stream;

        # For extended CONNECT: create unlimited Queue for async data delivery.
        # WebSocket CONNECT uses the C++ WebSocketStreamFrameState path —
        # the Queue is populated with one entry per complete WebSocket
        # message (a typed hash), not per raw transport chunk.  This avoids
        # O(N²) Qore-side binary concatenation for large WS messages.
        # Other extended-CONNECT tunnels (e.g. QUIC datagram tunnels) keep
        # the raw-byte Queue contract.
        *Queue stream_data_queue;
        bool stream_uses_frame_state = False;
        if (is_extended_connect) {
            stream_data_queue = new Queue();
            if (is_websocket_connect) {
                listener.registerQuicConnectStreamFrameState(session_id, stream_id,
                    stream_data_queue);
                stream_uses_frame_state = True;
            } else {
                listener.registerQuicConnectStreamQueue(session_id, stream_id,
                    stream_data_queue);
            }
            # Register the Queue with the H3 poll operation for dispatch tracking; a Queue of a stream whose session
            # has closed meanwhile is not registered, and gets the end of the stream (qore#7836)
            h3op.registerStreamQueue(session_id, stream_id, stream_data_queue, !stream_uses_frame_state);
        }

        # Create send-and-wake wrapper for handler threads (HTTP/3 version).
        # Same interface as the HTTP/2 wrapper — handlers use this uniformly
        # regardless of protocol.  Uses CV-based waitForQuicStreamDrain()
        # for efficient backpressure instead of polling.
        hash<auto> send_settings = getStreamSendSettings(linfo.http_listener);
        HttpServer::StreamSendBound send_bound = HttpServer::StreamSendBound::forHeaderInfo(
            HttpServer::StreamInteractiveStallTimeout, send_settings);
        code<nothing(*binary, bool)> send_stream_data = sub (*binary data, bool end_stream = False) {
            send_bound.sendOrReset(listener, session_id, stream_id, data, end_stream,
                sub () { controller.wakeSocket(listener); });
        };

        # Lazily allocated only if this stream uses watch_stream_close, register_sse_close_notify,
        # or register_stream_listener (zero per-request allocation on ordinary requests).
        *Priv::StreamListenerSlot stream_slot;

        # Convert to HttpConnectionInfo (same dispatch chain as HTTP/2)
        hash<HttpConnectionInfo> conn_info = <HttpConnectionInfo>{
            "sock": listener,
            "hdr": hdr,
            "header_info": send_settings + {
                "http3": True,
                "session_id": session_id,
                "stream_id": stream_id,
                "is_extended_connect": is_extended_connect,
                "is_websocket_connect": is_websocket_connect,
                "accept-encoding": accept_encoding,
                "body": body_streaming ? NOTHING : request.body,
                "body_streaming": body_streaming,
                "headers_end_stream": request.headers_end_stream ?? False,
                "stream_data_queue": stream_data_queue,
                "stream_uses_frame_state": stream_uses_frame_state,
                "send_stream_data": send_stream_data,
                "io_wake": sub () { controller.wakeSocket(listener); },
                # Reports the transmission result of the response on this stream;
                # see watchMultiplexedResponseSend()
                "watch_response_send": sub (code<nothing(bool)> callback) {
                    watchMultiplexedResponseSend(new_cinfo.target, remove callback,
                        bool sub (code<nothing(bool)> cb) {
                            return h3op.watchResponseSend(session_id, stream_id, cb);
                        }, log_context);
                },
                "watch_stream_close": code<nothing()> sub (code<nothing()> callback) {
                    Priv::StreamListenerSlot slot = getH3StreamSlot(\stream_slot, h3op, session_id, stream_id);
                    return watchStreamClose(slot, remove callback,
                        bool sub () {
                            return h3op.isStreamPeerClosed(session_id, stream_id);
                        }, log_context);
                },
                "is_stream_peer_closed": bool sub () {
                    return h3op.isStreamPeerClosed(session_id, stream_id);
                },
                "register_stream_listener": sub (object listener) {
                    check_thread_callable(listener, "Http3ServerPollOperation::registerStreamListener()");
                    Priv::StreamListenerSlot slot = getH3StreamSlot(\stream_slot, h3op, session_id, stream_id);
                    # Preserves existing replacement semantics among register_stream_listener callers while
                    # refusing a slot held by watch_stream_close or register_sse_close_notify.
                    int token = slot.reserve(True);
                    slot.register(token, listener);
                },
                # removes the listener of a stream that has ended
                "deregister_stream_listener": sub () {
                    if (stream_slot) {
                        stream_slot.releaseRaw();
                    }
                },
                # Wires an SSE response stream to the QUIC stream-teardown
                # notification.  QUIC multiplexes every session onto the shared
                # listener socket, so neither a socket close nor a failed write
                # can report that this one stream (or its session) died; see
                # HttpServerAsyncIo::SseStreamCloseNotifier.
                "register_sse_close_notify": sub (object sse_conn) {
                    Priv::StreamListenerSlot slot = getH3StreamSlot(\stream_slot, h3op, session_id, stream_id);
                    int token = slot.reserve();
                    on_error slot.release(token);
                    HttpServerAsyncIo::AbstractSseConnection sse = cast<HttpServerAsyncIo::AbstractSseConnection>(
                        sse_conn);
                    HttpServerAsyncIo::SseStreamCloseNotifier notifier(sse,
                        bool sub () {
                            return h3op.isStreamPeerClosed(session_id, stream_id);
                        },
                        getSseDeregistration(uh, sse, sub () {
                            slot.release(token);
                        }));
                    bool drains = registerSseStream(uh, linfo.http_listener, sse);
                    on_error deregisterSseStream(uh, get_object_unique_hash(sse));
                    slot.register(token, notifier);
                    watchSseServerEnd(new_cinfo.target, sse, notifier, log_context);
                    sse.setHeartbeatRunner(getSseHeartbeatRunner(new_cinfo.target, listener,
                        new_cinfo.listener, session_id, log_context));
                    if (drains) {
                        endDrainingSseStreams((sse,));
                    }
                },
                "register_persistent_queue": sub (string key, Queue q,
                        *code<bool(hash<auto>)> filter, *object owner) {
                    # the key of the QUIC session, as the server derives it
                    HttpAsyncSocketIoController::checkPersistentQueueKey(key,
                        get_object_unique_hash(listener) + ":quic:" + session_id);
                    self.registerPersistentQueue(key, q, filter, owner);
                    # Bind the queue to the QUIC session so libqore delivers a
                    # close signal on peer stream reset / session close, releasing
                    # the dedicated handler thread even though disconnect() does
                    # not close a multiplexed connection (issue #5339).
                    h3op.registerPersistentSessionQueue(session_id, q);
                },
                "deregister_persistent_queue": sub (string key) {
                    HttpAsyncSocketIoController::checkPersistentQueueKey(key,
                        get_object_unique_hash(listener) + ":quic:" + session_id);
                    self.deregisterPersistentQueue(key);
                    h3op.deregisterPersistentSessionQueue(session_id);
                },
                # NOTE: resume_body_streaming is NOTHING for HTTP/3 because
                # the h3op is already resumed during dispatch (getOutput()
                # atomically transitions to STATE_READING).  Calling
                # resumeMultiplexedReading() from a handler thread races with
                # the I/O thread's dispatch of subsequent requests.
                "resume_body_streaming": NOTHING,
            },
            "listener": linfo.http_listener,
            "cx": cx,
            "keep_alive": True,
            "ssl": True,  # QUIC always uses TLS
        };
        if (is_websocket_connect) {
            conn_info.header_info.set_websocket_message_limit = sub (int size) {
                h3op.setStreamWebSocketMessageLimit(session_id, stream_id, size);
            };
        }
        # the character sets and the media type of the request, as for HTTP/1.x (qore#6318, qore#6333)
        conn_info.header_info += Priv::http_request_header_info(hdr);

        # Check for persistent queue — if a dedicated thread is waiting for this
        # connection, route the request to it instead of the pool
        *code<nothing()> resume_reading;
        if (body_streaming) {
            # Remember whether the connection's own dispatch thread is sandboxed (e.g. a listener added by sandboxed
            # code): if so, never arm or use the server's authority so the connection stays in its listener's sandbox
            # (qore#9767).
            bool connection_sandboxed = SandboxManager::isSandboxed();
            if (!connection_sandboxed) {
                ensureServerResumeNotifier();
            }
            Mutex h3_resume_m();
            Counter h3_resume_once(1);
            resume_reading = sub () {
                defer_thread_cancel(sub () {
                    bool should_resume = False;
                    {
                        AutoLock al(h3_resume_m);
                        if (h3_resume_once.getCount() > 0) {
                            h3_resume_once.dec();
                            should_resume = True;
                        }
                    }
                    if (should_resume) {
                        bool submitted = False;
                        try {
                            if (connection_sandboxed) {
                                resumeMultiplexedReading(h3op, uh, HttpConnectionState::Http3, \submitted);
                            } else {
                                resumeMultiplexedReadingWithServerAuthority(h3op, uh, HttpConnectionState::Http3,
                                    \submitted);
                            }
                        } catch () {
                            # Failed before submission (e.g. unarmed server resume notifier): release the claim so
                            # another caller (such as a persistent session handler) can still retry the resume.
                            if (!submitted) {
                                AutoLock al(h3_resume_m);
                                h3_resume_once.inc();
                            }
                            rethrow;
                        }
                    }
                });
            };
        }
        # asked without the mutex first, as few connections have such a session; one that starts after this is not
        # missed: a request that waits asks again under the mutex (see HttpRequestPlace::prepare()), and
        # sessionStarted() asks for those that wait already; one that has a free handler thread is handled as if it had
        # come before the session
        if (persistent_queues{persistent_uh}
                && pushMultiplexedRequest(persistent_uh, conn_info, stream_id, resume_reading)) {
            return;
        }

        # The HTTP server does not interpret any application-specific
        # persistent-session control header.  A request that arrives for a
        # persistent session whose dedicated loop has already deregistered
        # its queue simply falls through to normal handler-pool dispatch;
        # the handler owns the persistent-session protocol and is
        # responsible for responding appropriately (idempotently) to such a
        # request.  The dedicated loop now stays bound for the connection's
        # lifetime for handlers that request it
        # (keepPersistentConnectionDedicated()), so an end-of-session
        # request reaches the live loop and is recognised generically via
        # AbstractHttpRequestHandler::isPersistentSessionEndRequest().

        if (body_streaming && !listener.isQuicStreamComplete(session_id, stream_id)
                && canDeferRequestBody(new_cinfo.target, conn_info)) {
            # the operations hold this controller until the request has been dispatched
            HttpAsyncSocketIoController ctrl @= self;
            Priv::Http3DeferredBody body(controller, deferred_bodies, persistent_uh, conn_info.listener, h3op, listener,
                    session_id, stream_id, sub (hash<auto> error) {
                ctrl.reportAbortedBody(new_cinfo.target, conn_info, error);
            }, sub (Priv::Http3DeferredBody b) {
                # nobody waits for the answer: the request is not handled
                if (b.endAborted()) {
                    # also if the report to the target left the thread canceled
                    defer_thread_cancel(sub () {
                        try {
                            listener.cleanupQuicStream(session_id, stream_id);
                        } catch () {}
                    });
                    return;
                }
                # a copy: the closure must not hold the body, which holds the closure
                hash<HttpConnectionInfo> info = conn_info;
                info.header_info.deferred_body = b;
                ctrl.dispatchHttp3Request(new_cinfo, info, listener, uh, session_id, stream_id);
            });
            body.start();
            return;
        }
        dispatchHttp3Request(new_cinfo, conn_info, listener, uh, session_id, stream_id, True, resume_reading);
    }

    #! Prepares an HTTP/3 request and submits it to the handler pool
    /** @param new_cinfo the connection entry of the request; its target can be a deleted one
        @param conn_info the request
        @param listener the UDP socket of the listener
        @param uh the key of the listener's entry in \c connections
        @param session_id the request's QUIC session
        @param stream_id the request's stream
        @param to_session True if a request that waits is given to the connection's persistent session when there is
        one; not for a request whose body was collected
        @param resume_reading the call that resumes the connection's reads, for the persistent session
        @param place the request's place among the handler threads of its connection, if it has waited for one
    */
    private:internal dispatchHttp3Request(hash<HttpActiveConnectionInfo> new_cinfo, hash<HttpConnectionInfo> conn_info,
            Socket listener, string uh, int session_id, int stream_id, bool to_session = False,
            *code<nothing()> resume_reading, *Priv::HttpRequestPlace place) {
        string base_uh = get_object_unique_hash(listener);
        *HttpServer::DeferredRequestBody deferred = conn_info.header_info.deferred_body;
        if (!place) {
            if (int max = getMaxConnectionHandlerThreads(conn_info.listener)) {
                string conn = base_uh + ":quic:" + session_id;
                # the place is lost otherwise if this thread is canceled here
                on_error if (place) {
                    place.release();
                }
                bool connect = conn_info.header_info.is_extended_connect;
                place = places.take(conn, max, listener, connect);
                if (place) {
                    # streams that the client has reset count until their handlers have returned, so that its next
                    # requests can wait at the client, where this server does not see them
                    if (place.number >= Http3ServerPollOperation::getMaxClientStreams()) {
                        logStreamLimit(cast<Http3ServerPollOperation>(new_cinfo.stream_op), session_id, place);
                    }
                } else {
                    # the operation holds this controller while the request waits
                    HttpAsyncSocketIoController ctrl @= self;
                    Http3ServerPollOperation h3op = cast<Http3ServerPollOperation>(new_cinfo.stream_op);
                    waitForPlace(conn, max, listener,
                            new Priv::Http3WaitingStream(h3op, listener, session_id, stream_id), deferred,
                            to_session ? getSessionCode(conn, conn_info, stream_id, resume_reading) : NOTHING,
                            sub (Priv::HttpRequestPlace p) {
                        ctrl.dispatchHttp3Request(new_cinfo, conn_info, listener, uh, session_id, stream_id,
                            False, NOTHING, p);
                    }, connect);
                    return;
                }
            }
        }
        # the task releases the body of a request that was submitted
        bool submitted = False;
        on_exit if (!submitted) {
            on_exit if (place) {
                place.handlerReturned();
            }
            if (deferred) {
                deferred.release();
            }
        }
        # the place of the request while it waits for a thread, if their number has a limit
        *Priv::HttpWaitingRequest waiting;
        # Give the target a protocol-independent admission point before the shared handler queue.
        try {
            *hash<HttpRequestResultInfo> prepared_result;
            if (waiting_requests && !(waiting = waiting_requests.take())) {
                prepared_result = refuseWaitingRequest(conn_info);
            } else {
                prepared_result = new_cinfo.target.prepareHttpRequest(conn_info);
            }
            if (prepared_result) {
                # also in a canceled thread
                on_exit defer_thread_cancel(sub () {
                    try {
                        listener.cleanupQuicStream(session_id, stream_id);
                    } catch () {}
                });
                handleHttp3MultiplexedResult(uh, new_cinfo, session_id, stream_id, prepared_result, place,
                    conn_info.cx."log-context");
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # the target was deleted after the test above, by another thread (qore#8067)
                if (!new_cinfo.target) {
                    refuseHttp3RequestOfDeletedTarget(uh, new_cinfo, base_uh, session_id, stream_id,
                        conn_info);
                    return;
                }
                logRequest(conn_info, LoggerLevel::ERROR,
                    "Error preparing HTTP/3 request session=%d stream=%d: %s",
                    session_id, stream_id, log_get_masked_exception_summary(ex));
                try {
                    listener.submitQuicResponse(session_id, stream_id, 500,
                        {"content-type": "text/plain"}, "Internal Server Error");
                } catch () {}
                wakeSocketIfPresent(listener, uh, "HTTP/3 preparation error response", conn_info);
                try {
                    listener.cleanupQuicStream(session_id, stream_id);
                } catch () {}
            });
            return;
        }

        # Dispatch to handler thread pool
        # NOTE: for body_streaming requests, HttpServer calls resume_body_streaming (in
        # header-info) as an *early* resume right after the framework finishes reading the
        # body.  This keeps the QUIC session alive (PING, SETTINGS, other streams) during
        # long-running handlers.  The resumeMultiplexedReading() calls below are a *safety
        # net* that guarantee the h3op is resumed even when the early resume was not called:
        #   - wantsBodyStreaming() handlers that read the body themselves
        #   - error paths during framework body reading (timeout, max_body, etc.)
        # resumeMultiplexedReading() silently handles double-resume (catches STATE-ERROR).
        try {
            if (waiting && deferred) {
                cast<Priv::HttpDeferredBody>(deferred).setWaiting(waiting);
            }
            # a request of the controller: a task that cannot run it cancels its preparation and releases its stream
            # (qore#7011)
            submitTaskOfKind(Priv::HttpHandlerTaskKind::SelfEnding, new_cinfo.target, sub () {
                # last, also if the end of the request raises an error: the next request of the connection can start
                on_exit if (place) {
                    place.handlerReturned();
                }
                # a thread has the request
                if (waiting) {
                    waiting.started();
                }
                # the connection of the request that this thread runs (see running_stream_conn, qore#7692), cleared
                # when the task ends, in the cleanup block below
                Priv::running_stream_conn = uh;
                # the hold of the request's result (see HttpRequestResultInfo::request_hold), released in the cleanup
                # block below once the stream has been cleaned up, while the thread's connection is still set, so that
                # the stop of a destructor of the server that the release runs does not wait for this request
                # (qore#7509)
                *object request_hold;
                # The session's record of the stream is released once the request has been handled, also of a request
                # that was dispatched whole, whose reset by the client the session records.  The session keeps the
                # record of a tunnel (an extended CONNECT stream) while its stream is open, so that the tunnel works
                # after the dispatch has returned, and releases it when the stream closes; without this, a long-lived
                # session kept the record of every tunnel that it served, and a drain or a GOAWAY never ended it
                # (qore#7786)
                # NOTE: on_exit must be at closure scope (not inside if-block), otherwise the cleanup fires immediately
                # when the if-block exits
                on_exit {
                    # the connection is cleared last, also when the release of the hold raises an error
                    on_exit Priv::running_stream_conn = NOTHING;
                    # also in a canceled thread
                    defer_thread_cancel(sub () {
                        if (deferred) {
                            deferred.release();
                        }
                        try {
                            listener.cleanupQuicStream(session_id, stream_id);
                        } catch () {}
                    });
                    remove request_hold;
                }
                if (Priv::aborting_task) {
                    # the task cannot run the request (qore#7011): its controller was deleted, the pool canceled it,
                    # or the target's dispatch context could not be saved; the stream is released by the cleanup
                    # block above.  The client is told before that the request was not processed, as the connection
                    # stays open: a complete request would get neither an answer nor a reset otherwise
                    on_exit HttpAsyncSocketIoController::refuseHttp3Stream(new_cinfo, session_id, stream_id);
                    # a target that was deleted (it is no value for its class type then, qore#7760) has no
                    # preparation to cancel
                    if (*HttpAsyncTarget t = new_cinfo.target) {
                        HttpAsyncSocketIoController::abortMultiplexedRequest(t, conn_info);
                    }
                    return;
                }
                if (deferred && !defer_thread_cancel(\deferred.take())) {
                    # the client is gone: only the preparation is to be canceled
                    HttpAsyncSocketIoController::abortMultiplexedRequest(new_cinfo.target, conn_info);
                    return;
                }
                try {
                    hash<HttpRequestResultInfo> result = new_cinfo.target.onHttpRequest(conn_info);
                    request_hold = result.request_hold;
                    if (result.persistent_request_end) {
                        persistentRequestReturned(new_cinfo.target, conn_info, result.persistent_request_end);
                    }
                    # NOTE: no resumeMultiplexedReading() needed here — the h3op
                    # was already resumed during dispatch (getOutput() atomically
                    # transitions to STATE_READING + submitConnectionOp() resubmits
                    # it to the I/O controller).  Calling resumeMultiplexedReading()
                    # from this handler thread races with the I/O thread's dispatch
                    # of subsequent requests, causing lost requests and 30s timeouts.
                    handleHttp3MultiplexedResult(uh, new_cinfo, session_id, stream_id, result, place,
                        conn_info.cx."log-context");
                } catch (hash<ExceptionInfo> ex) {
                    # also in a canceled thread: the client gets an answer
                    defer_thread_cancel(sub () {
                        # a target that was deleted (no value) refuses the request; the listener stops accepting; the
                        # stream is cleaned up when the task ends (qore#8091)
                        if (!new_cinfo.target) {
                            refuseHttp3RequestOfDeletedTarget(uh, new_cinfo, get_object_unique_hash(listener),
                                session_id, stream_id, conn_info);
                            return;
                        }
                        logRequest(conn_info, LoggerLevel::ERROR,
                            "Error handling HTTP/3 request session=%d stream=%d: %s",
                            session_id, stream_id, log_get_masked_exception_summary(ex));
                        try {
                            listener.submitQuicResponse(session_id, stream_id, 500,
                                {"content-type": "text/plain"},
                                "Internal Server Error");
                        } catch (hash<ExceptionInfo> ex2) {
                            logRequest(conn_info, LoggerLevel::DEBUG,
                                "failed to send 500 response for session=%d "
                                "stream=%d: %s", session_id, stream_id, log_get_masked_exception_summary(ex2));
                        }
                        wakeSocketIfPresent(listener, uh, "HTTP/3 handler error response", conn_info);
                    });
                }
            });
            submitted = True;
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # a target that was deleted (no value) cannot take the task: the request is refused, and the listener
                # stops accepting (qore#8091)
                if (!new_cinfo.target) {
                    refuseHttp3RequestOfDeletedTarget(uh, new_cinfo, base_uh, session_id, stream_id,
                        conn_info);
                    return;
                }
                logRequest(conn_info, LoggerLevel::ERROR,
                    "Failed to submit HTTP/3 handler for session=%d stream=%d: %s",
                    session_id, stream_id, log_get_masked_exception_summary(ex));
                try {
                    # a deleted target has no preparation to cancel (see Priv::HttpTaskHandoff::callTarget())
                    Priv::HttpTaskHandoff::callTarget(new_cinfo.target,
                        sub () { new_cinfo.target.cancelPreparedHttpRequest(conn_info); });
                } catch (hash<ExceptionInfo> cancel_ex) {
                    logRequest(conn_info, LoggerLevel::ERROR,
                        "Failed to cancel HTTP/3 request preparation for session=%d "
                        "stream=%d: %s", session_id, stream_id, log_get_masked_exception_summary(cancel_ex));
                }
                try {
                    listener.submitQuicResponse(session_id, stream_id, 503,
                        {"content-type": "text/plain"},
                        "Service Unavailable");
                } catch (hash<ExceptionInfo> ex2) {
                    logRequest(conn_info, LoggerLevel::DEBUG,
                        "failed to send 503 response for session=%d "
                        "stream=%d: %s", session_id, stream_id, log_get_masked_exception_summary(ex2));
                }
                wakeSocketIfPresent(listener, uh, "HTTP/3 submit failure response", conn_info);
                try {
                    listener.cleanupQuicStream(session_id, stream_id);
                } catch () {}
            });
        }
    }

    #! Logs that the client of an HTTP/3 connection can open no more streams, once for a connection
    /** Raises no exception, also in a canceled thread: the request goes on
    */
    private:internal logStreamLimit(Http3ServerPollOperation h3op, int session_id, Priv::HttpRequestPlace place) {
        defer_thread_cancel(sub () {
            try {
                if (h3op.getHeldStreamCount(session_id)) {
                    if (*string msg = places.getStreamLimitMessage(place)) {
                        logIntern(LoggerLevel::WARN, "%s", msg);
                    }
                }
            } catch () {
            }
        });
    }

    #! Returns the connection entry of a request of an HTTP/3 listener whose target was deleted (qore#8016)
    /** A method of its own, so that its code is out of the path of every request (see handleHttp3Request())

        @param conn the listener's connection entry (HttpListenerInfo::h3_conn)
        @param owner the hash that the listener is registered with

        @return the entry, with a target that refuses the listener's requests and stops its accepts (see
        Priv::DeletedTargetRefusal)
    */
    private:internal hash<HttpActiveConnectionInfo> getH3ConnectionOfDeletedTarget(
            hash<HttpActiveConnectionInfo> conn, string owner) {
        conn.target = new Priv::DeletedTargetRefusal(self, owner);
        return conn;
    }

    #! Refuses an HTTP/3 request whose listener's target was deleted after the request tested it (qore#8067)
    /** As for a target that was deleted before (Priv::DeletedTargetRefusal, qore#8016): the listener stops accepting,
        which is logged once, and the request is answered with 503 (Service Unavailable); the listener's operation
        was submitted again before.  A method of its own, so that its code is out of the path of every request

        @param uh the key of the listener's entry in \c connections
        @param cinfo the request's connection entry
        @param owner the hash that the listener is registered with
        @param session_id the request's QUIC session
        @param stream_id the request's stream
        @param log_context the object with the log value of the request, if any
    */
    private:internal refuseHttp3RequestOfDeletedTarget(string uh, hash<HttpActiveConnectionInfo> cinfo, string owner,
            int session_id, int stream_id, auto log_context) {
        on_exit {
            try {
                cinfo.sock.cleanupQuicStream(session_id, stream_id);
            } catch () {}
        }
        stopAcceptingOfDeleted(owner, "async target");
        handleHttp3MultiplexedResult(uh, cinfo, session_id, stream_id, Priv::DeletedTargetRefusal::refusal(), NOTHING,
            log_context);
    }

    #! Starts the producer of a response's body on a thread of its own, which gives the place of the request back
    /** Called with the cancellation of the thread deferred
    */
    private:internal startProducer(HttpServer::StreamResponseProducer producer, *Priv::HttpRequestPlace place) {
        if (!place) {
            startBodyThread(producer);
            return;
        }
        startBodyThread(producer, sub () { place.release(); });
        # not before: if no thread was started, the place is given back when the handler has returned
        place.body_thread = True;
    }

    #! Starts the thread that reads the body of an HTTP/2 or HTTP/3 response that the I/O thread may not read
    /** A subclass can override this method; it must start the producer, or raise an exception if it cannot

        @param producer the producer of the body; the headers of the response were submitted already
        @param at_end to be given to the producer: called when the body has been read; an override must pass it on, as
        the request otherwise counts as one that is being handled until its connection ends

        @since %HttpServerAsyncIo 1.18
    */
    private startBodyThread(HttpServer::StreamResponseProducer producer, *code<nothing()> at_end) {
        producer.start(at_end);
    }

    #! Handles HTTP/3 multiplexed response from handler thread
    /** Uses submitQuicResponse() for the multiplexed path because
        continueReading() (called during dispatch) clears the h3op's
        request context.  The Http3Sending state is reserved for the
        sequential path where startSendResponse() is called before
        continueReading().

        Thread safety: submitQuicResponse() acquires the socket lock
        (priv->m) internally, so it is safe to call from handler
        threads while the I/O thread polls the same socket via
        continuePoll().

        The answer is also sent if the thread was canceled after the handler returned it

        A body that the I/O thread may not read is read on a thread of its own, which then gives the place of the
        request back

        @param place the place of the request, if it has one that the caller has not given back
    */
    private handleHttp3MultiplexedResult(string uh, hash<HttpActiveConnectionInfo> cinfo,
            int session_id, int stream_id, hash<HttpRequestResultInfo> result, *Priv::HttpRequestPlace place,
            auto log_context) {
        defer_thread_cancel(\sendHttp3MultiplexedResult(), uh, cinfo, session_id, stream_id, result, place,
            log_context);
    }

    #! Implements handleHttp3MultiplexedResult(), which defers the cancellation of the thread
    private:internal sendHttp3MultiplexedResult(string uh, hash<HttpActiveConnectionInfo> cinfo,
            int session_id, int stream_id, hash<HttpRequestResultInfo> result, *Priv::HttpRequestPlace place,
            auto log_context) {
        timeout response_delay = result.response_delay ?? 0ms;
        remove result.response_delay;
        if (response_delay > 0ms && responseRequiresHandlerThread(result)) {
            logRequest(log_context, LoggerLevel::WARN, "ignoring response_delay=%y for HTTP/3 session=%d "
                "stream=%d on %y: streaming/blocking responses cannot be paced on the "
                "dispatcher pool", response_delay, session_id, stream_id, uh);
            response_delay = 0ms;
        }
        if (deferRequestResult(uh, response_delay, sub () {
                handleHttp3MultiplexedResult(uh, cinfo, session_id, stream_id, result, NOTHING, log_context);
            })) {
            return;
        }

        if (result.close) {
            # For HTTP/3, don't close the entire connection — HTTP/3 is multiplexed,
            # so closing the connection would kill all active streams.  Instead, send
            # the error response on this stream and let the connection continue.
            logRequest(log_context, LoggerLevel::DEBUG, "HTTP/3 handler requested close for session %d stream %d on %y "
                "(stream-only; connection stays open)", session_id, stream_id, uh);
            if (result.code) {
                try {
                    cinfo.sock.submitQuicResponse(session_id, stream_id, result.code, result.hdr,
                        result.body);
                } catch (hash<ExceptionInfo> ex) {
                    logRequest(log_context, LoggerLevel::DEBUG, "HTTP/3 close response session=%d stream=%d failed: "
                        "%s", session_id, stream_id, log_get_masked_exception_summary(ex));
                }
            }
            controller.wakeSocket(cinfo.sock);
            return;
        }

        if (result.dedicated) {
            logRequest(log_context, LoggerLevel::DEBUG, "HTTP/3 session %d stream %d on %y handed to dedicated handler",
                session_id, stream_id, uh);
            return;
        }

        if (result.code && !result.streaming) {
            try {
                # Convert send_callback to InputStream for HTTP/3 (send_callback is
                # HTTP/1.x chunked-only; HTTP/3 uses QUIC DATA frames via InputStream)
                if (result.send_callback && !result.input_stream) {
                    auto cb = result.send_callback;
                    result.input_stream = new HttpServer::CallbackInputStream(
                        auto sub() { return cb(); }, cinfo.sock);
                    remove result.send_callback;
                    remove result.hdr."Transfer-Encoding";
                }

                # InputStream response body: try the fast path
                # (submit*StreamingResponseWithStream), which delegates to
                # the C++ vtable's isIoThreadSafe() check — that gate is the
                # authoritative one (Qore subclass overrides of
                # isIoThreadSafe() do NOT propagate to the C++ vtable).  If
                # the gate rejects (rv=1), the stream is truly unsafe for
                # the I/O thread — spawn a StreamResponseProducer to drain
                # it on a worker thread without materialization.
                if (result.input_stream) {
                    hash<auto> resp_hdr = result.hdr ?? {};
                    remove resp_hdr."Transfer-Encoding";
                    # the bounds of a body that the I/O thread sends, for the connection (qore#7280)
                    hash<auto> send_settings = getStreamSendSettings(cinfo.listener);
                    cinfo.sock.setQuicInputStreamSendBound(session_id, send_settings.stream_send_min_rate,
                        send_settings.stream_send_min_rate_window, HttpServer::StreamStallTimeout);
                    int rv = cinfo.sock.submitQuicStreamingResponseWithStream(
                        session_id, stream_id, result.code, resp_hdr, result.input_stream);
                    if (!rv) {
                        # Memory-backed stream — I/O thread drives it.
                        controller.wakeSocket(cinfo.sock);
                    } else {
                        # C++ gate rejected: non-I/O-thread-safe stream.
                        # Spawn a producer worker to push DATA frames.
                        cinfo.sock.submitQuicResponseStreaming(session_id, stream_id,
                            result.code, resp_hdr);
                        result.input_stream.unassignThread();
                        code<nothing()> wake_fn = sub () {
                            controller.wakeSocket(cinfo.sock);
                        };
                        HttpServer::StreamResponseProducer producer(cinfo.sock,
                            stream_id, session_id, result.input_stream, wake_fn,
                            HttpServer::StreamSendBound::forHeaderInfo(HttpServer::StreamStallTimeout,
                                getStreamSendSettings(cinfo.listener)));
                        startProducer(producer, place);
                        controller.wakeSocket(cinfo.sock);
                    }
                } else {
                    cinfo.sock.submitQuicResponse(session_id, stream_id, result.code,
                        result.hdr, result.body);
                    wakeSocketIfPresent(cinfo.sock, uh, "HTTP/3 handler response", log_context);
                }
            } catch (hash<ExceptionInfo> ex) {
                # the handler submitted the response on its stream itself (ex: with a poll operation): the stream is
                # left to it (qoretechnologies/qore#7212)
                if (ex.desc =~ /^response already submitted/) {
                    logRequest(log_context, LoggerLevel::DEBUG,
                        "HTTP/3 session=%d stream=%d on %y: the handler submitted the "
                        "response", session_id, stream_id, uh);
                    wakeSocketIfPresent(cinfo.sock, uh, "HTTP/3 response submitted by the handler", log_context);
                    return;
                }
                # the stream closed before the response, as when the client reset it at the deadline of its request
                # while the handler still ran: the client takes no response on it, and has nothing to be told
                # (qoretechnologies/qore#7803; a response with a body in memory is then not sent without an error, as
                # with HTTP/2)
                if (ex.err == "QUIC-STREAM-CLOSED") {
                    logRequest(log_context, LoggerLevel::DEBUG,
                        "HTTP/3 session=%d stream=%d on %y: the response is not sent: %s",
                        session_id, stream_id, uh, log_get_masked_exception_desc(ex));
                    return;
                }
                logRequest(log_context, LoggerLevel::ERROR,
                    "Error submitting HTTP/3 response for session=%d stream=%d on %y: %s",
                    session_id, stream_id, uh, log_get_masked_exception_summary(ex));
                # the client must not wait for a response that is not sent: a response that is refused before
                # anything is sent (such as a content-length that does not match its body) is answered with an
                # error; otherwise the stream is cancelled (qoretechnologies/qore#7212)
                try {
                    cinfo.sock.submitQuicResponse(session_id, stream_id, 500, {"Content-Type": "text/plain"},
                        HttpServer::HttpCodes{500});
                } catch (hash<ExceptionInfo> ex2) {
                    # a stream that has a response already, which the handler submitted itself, is left to it: it
                    # is complete or still being sent
                    if (ex2.desc !~ /^response already submitted/) {
                        try {
                            cinfo.sock.cancelQuicStream(session_id, stream_id);
                        } catch () {
                        }
                    }
                }
                wakeSocketIfPresent(cinfo.sock, uh, "HTTP/3 refused response", log_context);
            }
            # connections{uh} stays: it's the h3op's socket-level entry, not
            # per-request.  Cleaned up on h3op close/error or result.close.
            return;
        }

        if (result.streaming) {
            logRequest(log_context, LoggerLevel::DEBUG,
                "HTTP/3 streaming response for session=%d stream=%d on %y (type=%y)",
                session_id, stream_id, uh, result.stream_type);
            # The streaming handler manages the stream lifecycle directly
            # (SSE events sent via submitQuicStreamData).
            # h3op stays on the I/O thread handling other streams.
            # Wake the controller in case the handler already queued data.
            controller.wakeSocket(cinfo.sock);
            return;
        }

        # No response code — the handler already managed the response lifecycle
        # (e.g., persistent handler loop completed, WebSocket/SSE upgrade consumed the
        # response).  Just wake the controller and return; do NOT send a spurious 500
        # on the already-completed stream, which would corrupt the HTTP/3 session.
        if (!result.code) {
            logRequest(log_context, LoggerLevel::DEBUG, "HTTP/3 session %d stream %d on %y: handler already sent "
                "response (no code in result)", session_id, stream_id, uh);
            controller.wakeSocket(cinfo.sock);
            return;
        }
    }

    #! Submits an SSL handshake operation
    private submitSslOp(Socket sock, string uh, AbstractPollOperation ssl_op,
            hash<HttpListenerInfo> linfo, string http_version, string owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # The listener can disappear during TLS setup. Stop it by the key saved by the accept operation.
        if (!linfo.listener) {
            stopAcceptingOfDeleted(owner, "listening socket", linfo.registration);
        }
        {
            AutoWriteLock al(m_pin);
            if (stopping || stopped_accepting{owner} || !exists listeners{owner}) {
                remove connections{uh};
                try { sock.close(); } catch () {}
                return;
            }
        }
        try {
            # the operation holds this controller until its completion has run (see submitConnectionOpIntern(),
            # qore#6967)
            HttpAsyncSocketIoController ctrl @= self;
            auto wrapped_op = new DelegatingPollOperation(ssl_op,
                sub (hash<SocketPollResultInfo> result) {
                    ctrl.handleSslResult(result, uh, linfo, http_version, owner);
                });
            controller.submit(<SocketPollOperationInfo>{
                "sock": sock,
                "spop": wrapped_op,
                "owner": owner,
                "to": io_operation_timeout,
            });
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::ERROR, "Failed to submit SSL op for %s: %s", uh,
                log_get_masked_exception_summary(ex));
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { sock.close(); } catch () {}
        }
    }

    #! Handles SSL handshake result
    /** @param owner the unique hash of the listener that accepted the connection
    */
    private handleSslResult(hash<SocketPollResultInfo> result, string uh,
            hash<HttpListenerInfo> linfo, string http_version, string owner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (result.canceled) {
            bool shutting_down;
            {
                AutoWriteLock al(m_pin);
                shutting_down = stopping;
                remove connections{uh};
            }
            # A cancel during shutdown is routine; at any other time it means an
            # in-flight TLS handshake was torn down for a reason the client can only
            # observe as an unexplained connection close, so make it visible.
            logIntern(shutting_down ? LoggerLevel::DEBUG : LoggerLevel::WARN,
                "SSL handshake canceled for %s%s", uh, shutting_down ? " (shutting down)" : "");
            return;
        }

        if (result.ex) {
            # a failed handshake is caused by the peer (no TLS, an aborted or refused handshake, or its deadline),
            # which any peer can cause at any rate, or by the server (a certificate or key that no client accepts):
            # the first failure of the listener in an interval is logged at WARN, the others at INFO (see
            # HttpHandshakeFailureLog)
            *hash<HttpActiveConnectionInfo> cinfo;
            hash<HttpHandshakeFailureLevelInfo> level_info;
            {
                AutoWriteLock al(m_pin);
                cinfo = remove connections{uh};
                # a failure that ends after its listener stopped or was removed is not recorded, as the listener's
                # record was forgotten then and would not be again
                level_info = (stopping || stopped_accepting{owner} || !exists listeners{owner})
                    ? <HttpHandshakeFailureLevelInfo>{"level": LoggerLevel::INFO}
                    : handshake_failures.record(owner);
            }
            # the listener is named, so that a listener whose every handshake fails can be told from the others
            logIntern(level_info.level, "SSL handshake error for %s on listener %s: %s%s",
                uh, linfo.desc ?? owner, log_get_masked_exception_summary(result.ex), level_info.info_count
                    ? sprintf(" (%d more failed TLS handshake%s of the listener logged at INFO since the last one "
                        "logged at WARN)", level_info.info_count, level_info.info_count == 1 ? "" : "s")
                    : "");
            if (cinfo) {
                dispatchOnError(cinfo.target, result.sock, result.ex, cinfo.listener, cinfo.cx, uh,
                    "SSL error");
            }
            try { cast<Socket>(result.sock).close(); } catch () {}
            return;
        }

        # SSL handshake complete - socket is now stable and validated
        Socket sock = result.sock;
        hash<auto> cx = getActiveConnectionContext(uh);
        hash<auto> peer_info = cx.peer;
        hash<auto> socket_info = cx.socket;

        hash<auto> ssl_output = result.spop.getOutput();
        *string negotiated = ssl_output.negotiated_protocol;
        bool is_http2 = ssl_output.is_http2;

        if ((http_version == HttpVersionMode::Http20 || http_version == "2") && !is_http2) {
            logIntern(LoggerLevel::WARN, "HTTP/2 required but client negotiated: %y", negotiated ?? "none");
            try { sock.close(); } catch () {}
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            return;
        }

        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO,
                    "SSL handshake complete: sock=%s negotiated=%y http2=%y",
                    uh, negotiated ?? "none", is_http2);
            }
        }

        try {
            hash<HttpActiveConnectionInfo> cinfo;
            # set if the drain had started when the connection was registered (qore#7438)
            bool drain_new;
            if (is_http2) {
                Http2PollOperation h2op(sock, True);
                {
                    AutoWriteLock al(m_pin);
                    # Check if connection still exists (may have been removed during shutdown)
                    if (!connections.hasKey(uh)) {
                        try { sock.close(); } catch () {}
                        return;
                    }
                    # Cast to typed hash to update fields and assign back
                    hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                    conn_info.state = HttpConnectionState::Http2;
                    conn_info.stream_op = h2op;
                    conn_info.is_http2 = True;
                    conn_info.ssl = True;
                    # Update cx with real peer info now that socket is stable
                    conn_info.cx.peer = peer_info;
                    conn_info.cx.socket = socket_info;
                    if (exists cx{"peer-info-future"}) {
                        conn_info.cx{"peer-info-future"} = cx{"peer-info-future"};
                    } else {
                        remove conn_info.cx{"peer-info-future"};
                    }
                    cinfo = putConnUnlocked(uh, conn_info);
                    drain_new = draining && drainsListenerUnlocked(conn_info.listener);
                }
            } else {
                # the listener has fast routes: the first request is read by the fused idle + read header operation,
                # which answers a request that a route qualifies for on the I/O thread (see handleAcceptComplete())
                *AbstractPollOperation first_request_op;
                timeout first_request_wait = io_operation_timeout;
                if (sock.hasHttpFastRoutes()) {
                    first_request_op = sock.startPollIdleAndReadHttpHeader(first_request_wait);
                }
                {
                    AutoWriteLock al(m_pin);
                    # Check if connection still exists (may have been removed during shutdown)
                    if (!connections.hasKey(uh)) {
                        try { sock.close(); } catch () {}
                        return;
                    }
                    # Cast to typed hash to update fields and assign back
                    hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                    if (first_request_op) {
                        conn_info.state = HttpConnectionState::SendAndReadHeader;
                        conn_info.stream_op = first_request_op;
                        conn_info.ttl = first_request_wait;
                    } else {
                        conn_info.state = HttpConnectionState::ReadHeader;
                    }
                    conn_info.is_http2 = False;
                    conn_info.ssl = True;
                    # Update cx with real peer info now that socket is stable
                    conn_info.cx.peer = peer_info;
                    conn_info.cx.socket = socket_info;
                    if (exists cx{"peer-info-future"}) {
                        conn_info.cx{"peer-info-future"} = cx{"peer-info-future"};
                    } else {
                        remove conn_info.cx{"peer-info-future"};
                    }
                    cinfo = putConnUnlocked(uh, conn_info);
                    drain_new = draining && drainsListenerUnlocked(conn_info.listener);
                }
            }

            submitConnectionOp(uh, cinfo);
            # a TLS handshake that was in progress when the drain started, which the drain's snapshot of the
            # connections did not have as a connection that waits for a request: it is drained as well (qore#7438)
            if (drain_new) {
                if (cinfo.stream_op instanceof Http2PollOperation) {
                    startH2Drain(cast<Http2PollOperation>(cinfo.stream_op));
                } else {
                    drainNewH1Connection(sock, uh);
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::ERROR, "SSL post-handshake setup failed for %s: %s", uh,
                log_get_masked_exception_summary(ex));
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { cast<Socket>(result.sock).close(); } catch () {}
        }
    }

    #! Resumes multiplexed reading after a handler completes body_streaming
    /** Calls continueReading() on the stream op, updates connection state, and resubmits
        the connection for I/O polling.  Silently catches exceptions if the op was already
        resumed (e.g. by resume_body_streaming).

        @param stream_op the Http2PollOperation or Http3ServerPollOperation to resume
        @param uh the unique connection handle
        @param state the connection state to set (HttpConnectionState::Http2 or Http3)
        @param submitted set to @ref True when the connection has been submitted for I/O polling or needs no
        submission
    */
    private resumeMultiplexedReading(AbstractPollOperation stream_op, string uh,
            string state, *reference<bool> submitted) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        try {
            call_object_method(stream_op, "continueReading");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "HTTP2-STATE-ERROR" && ex.err != "HTTP3-STATE-ERROR") {
                rethrow;
            }
            *string op_state;
            try {
                op_state = call_object_method(stream_op, "getState");
            } catch () {
            }

            if (op_state == "wait_read") {
                # The op has no request to consume, but may also no longer be
                # registered with the controller after the previous callback.
                # Re-submit it so queued response frames are flushed.
            } else {
                # Already in STATE_READING (getOutput() transitioned atomically)
                # or request pending dispatch — nothing to do here
                submitted = True;
                return;
            }
        }
        hash<HttpActiveConnectionInfo> resumed_cinfo;
        {
            AutoWriteLock al(m_pin);
            # the connection entry of an HTTP/3 listener is that of its current operation: one that failed meanwhile and
            # was replaced is not submitted again
            if (connections.hasKey(uh)
                    && (state != HttpConnectionState::Http3 || connections{uh}.stream_op === stream_op)) {
                hash<HttpActiveConnectionInfo> conn_info_upd =
                    cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                conn_info_upd.stream_op = stream_op;
                conn_info_upd.state = state;
                resumed_cinfo = putConnUnlocked(uh, conn_info_upd);
            }
        }
        if (resumed_cinfo) {
            submitConnectionOp(uh, resumed_cinfo);
            submitted = True;
            controller.wakeSocket(resumed_cinfo.sock);
        } else {
            submitted = True;
        }
    }

    #! Submits a connection operation, skipping the stopping check: the caller verified it, and counted the
    #! submission in \c submitting under the same lock (\c submitting.inc()), which this call ends (see
    #! submitCountedConnectionOp()); an uncounted call raises \c COUNTER-ERROR after the submission
    /** @param uh the connection's key
        @param cinfo the connection's entry
        @param gen the run of the controller (\c start_gen) read under the lock of the check
    */
    private submitConnectionOpUnlocked(string uh, hash<HttpActiveConnectionInfo> cinfo, int gen) {
        submitCountedConnectionOp(uh, cinfo, gen);
    }

    #! Returns @ref True "True" if the result body must be produced on a handler-pool thread
    /** Streaming responses (SSE/WebSocket), \c send_callback producers, and non-I/O-thread-safe
        @ref Qore::InputStream "InputStream" bodies all block the sending thread while user code
        produces data.  These must never be deferred: the delayed-response timer callback fires on
        the callback-dispatcher pool, and blocking there would stall the dispatcher — for an SSE
        stream, indefinitely.  \c response_delay is intended only for fixed-body overload
        backpressure responses, which submit without blocking.

        @param result the request result to inspect
        @return @ref True "True" if the result cannot be safely paced on the dispatcher pool
    */
    private bool responseRequiresHandlerThread(hash<HttpRequestResultInfo> result) {
        return result.streaming
            || exists result.send_callback
            || (exists result.input_stream && !result.input_stream.isIoThreadSafe());
    }

    # Returns True if the headers of an HTTP/1.x response with a streamed message body declare neither Content-Length
    # nor Transfer-Encoding, so the body is delimited by closing the connection: a response to an HTTP/1.0 request
    # with a body of unknown length (RFC 9112 sections 6.1 and 6.3)
    private static bool isCloseDelimited(*hash<auto> hdr) {
        hdr = HttpServer::http_canonicalize_reply_header_names(hdr);
        return !exists hdr."Content-Length" && !hdr."Transfer-Encoding";
    }

    # Returns True if an HTTP/1.x response streams an InputStream body that is delimited by closing the connection;
    # the stream poll operations cannot send such a body
    private static bool isCloseDelimitedStream(hash<HttpRequestResultInfo> result) {
        return exists result.input_stream && isCloseDelimited(result.hdr);
    }

    #! Returns the owner of the delayed-response timers of a connection or session
    /** The timers have an owner of their own, so that the flush of their callbacks by
        @ref cancelDelayedResponses() discards nothing else of the connection: a flush of the connection's own owner
        would discard the callbacks of its operations that are queued then, such as the completion of an operation
        that the removal of its listener has just canceled, which ends the connection and its streams.

        @param owner the connection/session owner
    */
    private static string getDelayedResponseOwner(string owner) {
        return owner + ":delayed-response";
    }

    #! Defers response processing without occupying a worker thread
    /** The timer is tagged with an owner derived from the connection owner (see getDelayedResponseOwner()) and
        tracked independently so shutdown and listener removal can cancel it before captured socket, target, and
        response objects are released.

        @param owner connection/session owner
        @param delay minimum delay before response processing
        @param callback protocol-specific response handler
        @return True when the response was deferred
    */
    private bool deferRequestResult(string owner, timeout delay,
            code<nothing()> callback) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (delay <= 0ms) {
            return False;
        }
        string delay_key;
        {
            AutoWriteLock al(m_pin);
            if (stopping || !connections.hasKey(owner)) {
                return True;
            }
            delay_key = sprintf("%s:%d", owner, ++delayed_response_seq);
            delayed_responses{delay_key} = <HttpDelayedResponseInfo>{
                "owner": owner,
                "timer_id": 0,
            };
            on_error remove delayed_responses{delay_key};
            # the timer holds this controller until it has run, as the operations do (see submitConnectionOpIntern(),
            # qore#6967): its closure's self does not hold the controller, and a cancellation cannot stop a timer whose
            # callback runs already, so that a destruction elsewhere could delete the controller under the callback
            HttpAsyncSocketIoController ctrl @= self;
            int timer_id = controller.addTimerDelay(delay, sub () {
                # pinned for the callback: see @ref httpasyncio_lock_pin
                RWLock ctrl_m_pin = ctrl.m;
                bool dispatch;
                {
                    AutoWriteLock wl(ctrl_m_pin);
                    *hash<HttpDelayedResponseInfo> delayed =
                        remove ctrl.delayed_responses{delay_key};
                    dispatch = exists delayed && !ctrl.stopping
                        && ctrl.connections.hasKey(owner);
                }
                if (dispatch) {
                    callback();
                }
            }, getDelayedResponseOwner(owner));
            hash<HttpDelayedResponseInfo> delayed = delayed_responses{delay_key};
            delayed.timer_id = timer_id;
            delayed_responses{delay_key} = delayed;
        }
        return True;
    }

    #! Cancels delayed responses belonging to the given connection/session owners
    private cancelDelayedResponses(*list<string> owners) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (!owners) {
            return;
        }
        hash<string, bool> owner_set = {};
        foreach string owner in (owners) {
            owner_set{owner} = True;
        }
        list<int> timer_ids;
        list<Socket> sockets;
        # the connections removed, whose responses are not sent
        list<hash<HttpActiveConnectionInfo>> removed;
        {
            AutoWriteLock al(m_pin);
            foreach string delay_key in (keys delayed_responses) {
                hash<HttpDelayedResponseInfo> delayed = delayed_responses{delay_key};
                if (owner_set{delayed.owner}) {
                    if (delayed.timer_id) {
                        timer_ids += delayed.timer_id;
                    }
                    remove delayed_responses{delay_key};
                }
            }
            foreach string owner in (owners) {
                *hash<HttpActiveConnectionInfo> cinfo = connections{owner};
                if (cinfo && cinfo.state == HttpConnectionState::ResponseDelay) {
                    sockets += cinfo.sock;
                    if (cinfo.after_send) {
                        push removed, cinfo;
                    }
                    remove connections{owner};
                }
            }
        }
        # each cleanup step is wrapped so a throw on one entry cannot abort the rest
        # (leaking delayed_responses/timer state or leaving ResponseDelay sockets open),
        # mirroring the exception handling in stop()
        foreach int timer_id in (timer_ids) {
            try {
                controller.cancelTimer(timer_id);
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "failed to cancel delayed response timer %d: %s",
                    timer_id, log_get_masked_exception_summary(ex));
            }
        }
        # waits for a timer callback that is running
        foreach string owner in (owners) {
            try {
                controller.flushCallbacksByOwner(getDelayedResponseOwner(owner));
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::ERROR, "failed to flush delayed response callbacks for %y: %s",
                    owner, log_get_masked_exception_summary(ex));
            }
        }
        foreach Socket sock in (sockets) {
            try { sock.close(); } catch () {}
        }
        # the after_send callbacks of the responses that are not sent are called on the handler pool (qore#7989)
        foreach hash<HttpActiveConnectionInfo> cinfo in (removed) {
            try {
                dispatchResponseSendResult(cinfo.target, cinfo.after_send, False);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cinfo, LoggerLevel::ERROR,
                    "failed to report a delayed response as not sent: %s",
                    log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Submits a connection operation based on connection state
    /** Checks the stopping flag before submitting; handler tasks may call this after stop() begins.
    */
    private submitConnectionOp(string uh, hash<HttpActiveConnectionInfo> cinfo) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # Check shutdown flag — handler tasks may call this after stop() begins
        bool stopped_conn;
        # the run of the controller that the check is made in (see submitCountedConnectionOp())
        int gen;
        {
            AutoWriteLock al(m_pin);
            if (stopping) {
                remove connections{uh};
                closeRefusedConnection(cinfo);
                stopped_conn = True;
            } else {
                # a stop waits for the submission (see submitCountedConnectionOp(), qore#8097)
                submitting.inc();
                gen = start_gen;
            }
        }
        if (stopped_conn) {
            # a connection dropped here has ended, as has its SSE stream if it has one (the stop's snapshot of the
            # connections did not include it); not in an on_exit block, which costs every call of this method
            endConnectionSseStream(uh, cinfo);
            return;
        }
        submitCountedConnectionOp(uh, cinfo, gen);
    }

    #! Submits a connection operation whose submission passed the stopping check and was counted in \c submitting
    /** The check and the submission are atomic with respect to a stop: a stop sets its flag, then waits for the
        counted submissions (waitConnectionSubmissions()) before it cancels the connections' operations, so that an
        operation is either refused by the check or submitted before the cancellation, which cancels it; none is
        submitted after it, also when the controller is deleted (qore#8097).  A submission whose count a stop in code
        that it calls released checks the controller again (refuseReleasedSubmission())

        @param uh the connection's key
        @param cinfo the connection's entry
        @param gen the run of the controller (\c start_gen) read under the lock of the stopping check, with the count:
        a start() after the check, even one while a stop that waits for this submission runs, makes the run greater,
        and the stop's \c stop_gen is then not less than \a gen
    */
    private:internal submitCountedConnectionOp(string uh, hash<HttpActiveConnectionInfo> cinfo, int gen) {
        # a local reference: the count ends also if the submission raises an exception
        Counter count = submitting;
        # the counts of the submissions that this thread is in, which a stop that the thread runs (from code that a
        # submission calls) releases while it runs (see stop())
        push Priv::submitting_conn_counts, count;
        # the releases of the thread's counts so far: a release in code that the submission calls is seen below
        int releases = Priv::submission_releases ?? 0;
        try {
            # test hook (a debug build of the library only, qore#8097)
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connection_submit_hook) {
                HttpAsyncSocketIoController::callConnectionSubmitHook(self, uh);
            }
            # code that the submission called made a stop or waited for one with this submission's count released: the
            # controller may have been stopped (and started again), or deleted, meanwhile, the stop having dropped the
            # connection's entry and closed its socket, so the stopping check is made again, and the submission is
            # refused as one that finds the controller stopping (qore#8097); static, as the method of a deleted object
            # cannot be called
            if ((Priv::submission_releases ?? 0) == releases
                    || !HttpAsyncSocketIoController::refuseReleasedSubmission(self, gen, uh, cinfo)) {
                submitConnectionOpIntern(uh, cinfo);
            }
        } catch (hash<ExceptionInfo> ex) {
            pop Priv::submitting_conn_counts;
            count.dec();
            rethrow;
        }
        pop Priv::submitting_conn_counts;
        count.dec();
    }

    #! Refuses a submission whose count was released while code that it called ran, if the controller was stopped,
    #! started again or deleted meanwhile (see submitCountedConnectionOp(), qore#8097)
    /** The stop dropped the connection's entry and closed its socket, so an operation submitted now would be
        registered for a connection that no stop or destructor cancels, or fail on the closed socket: the connection is
        ended as by a submission that finds the controller stopping (see submitConnectionOp()).  A controller that was
        started again after the stop is not stopping, but the stop dropped the entry all the same: the stop set
        \c stop_gen to the run that it stopped, which is not less than \a gen (a stop claimed in that run before the
        check left the controller stopped for the check, whose submissions close their connections after the
        response, and is refused too); a start() of the running controller claims no stop, and the submission is
        made.  A controller that was deleted meanwhile (no value here, as a deleted object is no
        value for a class type, qore#7760, or one deleted after the call, whose lock and members raise
        \c OBJECT-ALREADY-DELETED; the destructor's stop dropped the entry) refuses the submission as well: the
        connection is closed once, without the controller.  An exception of the check other than
        \c OBJECT-ALREADY-DELETED is raised after the connection is closed as by a refusal.  Static, as no method of a
        deleted controller can be called

        @param ctrl the controller of the submission; no value if it was deleted
        @param gen the run of the controller that the submission's check was made in
        @param uh the connection's key
        @param cinfo the connection's entry as the submission has it

        @return @ref True if the submission is refused
    */
    private:internal static bool refuseReleasedSubmission(*HttpAsyncSocketIoController ctrl, int gen, string uh,
            hash<HttpActiveConnectionInfo> cinfo) {
        # the controller was deleted while the submission's code ran
        bool deleted = !ctrl;
        if (!deleted) {
            try {
                AutoWriteLock al(ctrl.m);
                # a stop claimed after the submission's check set stop_gen to the run that it stopped, which is gen or a
                # later one; a stop claimed in gen's run before the check left the controller stopped for the check
                # (its submissions close their connections after the response), and a start() claims no stop
                if (!ctrl.stopping && !ctrl.has_been_stopped && ctrl.stop_gen < gen) {
                    return False;
                }
                remove ctrl.connections{uh};
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    # the connection is ended as by a refusal (the socket closed, a stream operation completed, so
                    # that a handler that waits for it resumes), then the caller's error path ends the dispatch
                    HttpAsyncSocketIoController::closeRefusedConnection(cinfo);
                    rethrow;
                }
                # the controller was deleted after the call
                deleted = True;
            }
        }
        HttpAsyncSocketIoController::closeRefusedConnection(cinfo);
        # test hook (a debug build of the library only, qore#8097)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_submission_refused_hook) {
            *code<nothing(string, bool)> hook = dbg_submission_refused_hook;
            if (hook) {
                try {
                    hook(uh, deleted);
                } catch () {
                }
            }
        }
        if (!deleted) {
            # the stream's end is reported once (the close callback is taken); a controller deleted after the check
            # cannot report it, and its destructor's stop reported it, as the connection's entry was in the stop's
            # snapshot (endSseStreams())
            try {
                ctrl.endConnectionSseStream(uh, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
        return True;
    }

    #! Closes the connection of a refused submission of a connection operation; raises no exception
    /** The shared UDP socket of an HTTP/3 connection is not closed.  The stream operation, if any, is completed, so
        that a handler thread that waits for it (\c done.waitForZero()) resumes: setCompletionContext() has not been
        called yet (it is called in submitConnectionOpIntern()), so onComplete() does not call
        handleConnectionResult(), it only signals the completion
    */
    private:internal static closeRefusedConnection(hash<HttpActiveConnectionInfo> cinfo) {
        if (cinfo.state != HttpConnectionState::Http3 && cinfo.state != HttpConnectionState::Http3Sending) {
            try { cinfo.sock.close(); } catch () {}
        }
        if (cinfo.stream_op) {
            try {
                cinfo.stream_op.onComplete(<SocketPollResultInfo>{});
            } catch () {
            }
        }
    }

    #! Releases the counts of the submissions of connection operations that the calling thread is in, for a stop or
    #! a wait for a stop that the thread makes from code that a submission calls; returns them for
    #! restoreThreadSubmissions() (qore#8097)
    /** The thread makes no submission until its stop or wait has returned, so no stop's wait for the submissions
        (waitConnectionSubmissions()) waits for a thread that waits itself.  The thread's list is cleared while the
        counts are released: a stop or wait nested in it (a destructor that the stop runs, a stop of another controller)
        releases nothing twice, and a submission that the thread makes meanwhile is counted in a list of its own.
        Raises no exception
    */
    private:internal static *hash<HttpReleasedSubmissionsInfo> releaseThreadSubmissions() {
        # read first: a thread variable cannot be changed any more when the module's variables have been released; a
        # controller can outlive them when the program ends
        if (!Priv::submitting_conn_counts) {
            return;
        }
        list<Counter> held = remove Priv::submitting_conn_counts;
        # a submission that resumes after the release checks the controller again (see submitCountedConnectionOp())
        Priv::submission_releases = (Priv::submission_releases ?? 0) + 1;
        hash<HttpReleasedSubmissionsInfo> rv({"held": held});
        foreach Counter count in (held) {
            try {
                count.dec();
                push rv.released, count;
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        return rv;
    }

    #! Takes the counts released by releaseThreadSubmissions() again, and restores the thread's list; raises no
    #! exception
    /** Only the counts that the release decremented are incremented, so the counts stay balanced.  The Counters are
        the thread's own references, so this is safe also when their controllers were deleted meanwhile
    */
    private:internal static restoreThreadSubmissions(hash<HttpReleasedSubmissionsInfo> released) {
        foreach Counter count in (released.released) {
            try {
                count.inc();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        Priv::submitting_conn_counts = released.held;
    }

    #! Waits for the counted submissions of connection operations (see submitCountedConnectionOp()); called by a stop
    #! after it set its flag, with no lock held
    /** Every stop waits: the stop of the running controller, a stop of the stopped controller, and a stop that joins a
        stop in progress (qore#8109), before it waits for that stop.  A stop that a submission runs in its own thread
        (from code that the submission calls, of this or another controller) released the counts of the thread's
        submissions (see stop()), as has a wait for the stop of the server in progress (waitForStopInProgress()) and
        the stop of a server (callWithThreadSubmissionsReleased()), so
        that it does not wait for itself, and that no stop waits for a thread whose own stop waits (for a submission,
        for the controller's handler pool, for a stop in progress or for the callbacks of the async I/O controller);
        such a submission checks the controller again when it resumes, and is refused if the controller was stopped,
        started again after a stop, or deleted meanwhile (see submitCountedConnectionOp()).  The wait does not
        form a cycle with the flushes of the callbacks of a stop in progress either (a stop or the destructor in a
        callback, qore#8182): the submission itself waits for no callback or stop, and code that it calls holds no
        count while it stops a controller or a server or waits for a server's stop.  The stop runs with thread
        cancellation deferred, so the wait is not interrupted by a cancellation in practice; an error of the wait is
        logged, and the stop goes on with its other steps, each of which handles its own error (a submission that is
        still pending can then be made after the cancellation).  Raises no exception
    */
    private:internal waitConnectionSubmissions() {
        if (!submitting.getCount()) {
            return;
        }
        # test hook (a debug build of the library only, qore#8097)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_submit_wait_hook) {
            try {
                dbg_stop_submit_wait_hook(self);
            } catch () {
            }
        }
        try {
            submitting.waitForZero();
        } catch (hash<ExceptionInfo> ex) {
            logShutdownException("waiting for the pending submissions of connection operations", ex);
            return;
        }
        # test hook (a debug build of the library only): the submissions that the stop waited for have been made, and
        # their threads go on (qore#8510)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_stop_phase_hook) {
            callStopPhaseHook("submissions-made");
        }
    }

    #! Returns @ref True "True" if removeListener() has removed \a listener (see \c removed_listeners)
    /** The listener is matched by identity against the removed listeners that still exist, of which there are
        rarely more than one or two, so no hash of the listener is made on the submission path; when none exists
        any more, the entries are purged and the check is turned off until the next removal.
    */
    private bool listenerRemoved(HttpServer::HttpListenerInterface listener) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        {
            AutoReadLock al(m_pin);
            bool any;
            foreach string k in (keys removed_listeners) {
                *object removed = removed_listeners{k};
                if (removed) {
                    if (removed == listener) {
                        return True;
                    }
                    any = True;
                }
            }
            if (any) {
                return False;
            }
        }
        AutoWriteLock al(m_pin);
        purgeRemovedListeners();
        return False;
    }

    #! Removes the entries of \c removed_listeners whose listener no longer exists; called with the write lock held
    private purgeRemovedListeners() {
        foreach string k in (keys removed_listeners) {
            if (!removed_listeners{k}) {
                remove removed_listeners{k};
            }
        }
        # a stopped controller keeps the checks until it is started again (qore#8128)
        have_removed_listeners = has_been_stopped || boolean(removed_listeners);
    }

    #! Shared implementation for submitConnectionOp / submitConnectionOpUnlocked
    private submitConnectionOpIntern(string uh, hash<HttpActiveConnectionInfo> cinfo) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AbstractPollOperation op;
        date timeout = io_operation_timeout;
        string owner = uh;

        @debug {
            if (accept_trace) {
                logIntern(LoggerLevel::INFO, "submitConnectionOpIntern: uh=%s state=%y", uh, cinfo.state);
            }
        }

        switch (cinfo.state) {
            case HttpConnectionState::Idle: {
                op = new HttpIdlePollOperation(cinfo.sock, cinfo.ttl);
                timeout = milliseconds(cinfo.ttl);
                break;
            }
            case HttpConnectionState::KeepAlive: {
                # TTL covers idle wait; safety margin covers header-read phase
                op = cinfo.keep_alive_op;
                timeout = milliseconds(cinfo.ttl) + io_operation_timeout;
                break;
            }
            case HttpConnectionState::ReadHeader: {
                op = cinfo.sock.startPollReadHttpHeader();
                break;
            }
            case HttpConnectionState::Http2: {
                if (!cinfo.stream_op) {
                    logIntern(LoggerLevel::ERROR, "HTTP/2 connection %s has no stream_op", uh);
                    return;
                }
                op = cinfo.stream_op;
                timeout = -1s;  # no timeout for HTTP/2 connections
                break;
            }
            case HttpConnectionState::Http2Sending: {
                if (!cinfo.stream_op) {
                    return;
                }
                op = cinfo.stream_op;
                timeout = io_operation_timeout;
                break;
            }
            case HttpConnectionState::Sse: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                # SSE queue wakeups are delivered by HttpSseStreamPollOperation's
                # EventNotifier; no periodic polling timeout is needed.
                timeout = -1s;
                break;
            }
            case HttpConnectionState::WebSocket: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                timeout = -1s;
                break;
            }
            case HttpConnectionState::Http3: {
                if (!cinfo.stream_op) {
                    logIntern(LoggerLevel::ERROR, "HTTP/3 connection %s has no stream_op", uh);
                    return;
                }
                op = cinfo.stream_op;
                timeout = -1s;  # no timeout for HTTP/3 connections
                break;
            }
            case HttpConnectionState::Http3Sending: {
                if (!cinfo.stream_op) {
                    return;
                }
                op = cinfo.stream_op;
                timeout = io_operation_timeout;
                break;
            }
            case HttpConnectionState::SendAndReadHeader: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                # TTL covers idle wait after send; safety margin covers send + header-read phases
                timeout = milliseconds(cinfo.ttl) + io_operation_timeout;
                break;
            }
            case HttpConnectionState::SendStreamAndReadHeader: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                # TTL covers idle wait after stream send; safety margin covers send + header-read phases
                timeout = milliseconds(cinfo.ttl) + io_operation_timeout;
                break;
            }
            case HttpConnectionState::SendStreamResponse: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                timeout = io_operation_timeout;
                break;
            }
            case HttpConnectionState::ReadBody: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                timeout = cinfo.pending_body
                    ? milliseconds(cinfo.pending_body.getWait())
                    : milliseconds(cinfo.pending_body_wait);
                break;
            }
            case HttpConnectionState::LingeringClose: {
                if (!cinfo.stream_op) return;
                op = cinfo.stream_op;
                timeout = getLingeringCloseTimeout();
                break;
            }
            default:
                logIntern(LoggerLevel::ERROR, "Unknown connection state %y for %s", cinfo.state, uh);
                return;
        }

        try {
            # Set completion context on operations that support it (our base class);
            # wrap C++ operations (startPollReadHttpHeader) in DelegatingPollOperation
            AbstractPollOperation submit_op;
            if (op instanceof HttpConnectionPollOperationBase) {
                cast<HttpConnectionPollOperationBase>(op).setCompletionContext(self, uh, cinfo.state,
                    cinfo.target);
                # kept with the operation: a stop removes the entry before the operation's end is reported
                auto log_context = cinfo.cx."log-context";
                if (log_context instanceof HttpRequestLogContext) {
                    cast<HttpConnectionPollOperationBase>(op).setLogContext(log_context);
                }
                submit_op = op;
            } else if (op instanceof Http3ServerPollOperation) {
                # Http3ServerPollOperation manages its own completion via
                # setCompletionContext/onComplete — no DelegatingPollOperation
                # wrapper needed.  Using a wrapper would break result.spop
                # (handleConnectionResult would receive the wrapper, not the
                # h3op, and the cast to Http3ServerPollOperation would fail).
                cast<Http3ServerPollOperation>(op).setConnectionCompletionContext(
                    self, uh, cinfo.state);
                submit_op = op;
            } else {
                # the closure captures only the state it reports, not the connection's entry: the operation is
                # held by the I/O controller for as long as it runs, and the entry would keep a stale copy of the
                # connection's listener, target and operations reachable from it
                string state = cinfo.state;
                # the operation holds this controller until its completion has run, as the operations whose
                # completion context is set do (HttpConnectionPollOperationBase::setCompletionContext()): the
                # closure's self does not hold it, and the controller was destroyed when the other operations that
                # held it ended, while this one was pending, so that its completion ran on the deleted controller, or
                # held the controller's lock while the controller and its lock were deleted (qore#6967); the
                # reference is opaque, like that one: nothing that the controller holds references this wrapper or
                # its closure (the global I/O controller does, until the completion has run), so it is in no cycle
                HttpAsyncSocketIoController ctrl @= self;
                code complete = sub (hash<SocketPollResultInfo> result) {
                    ctrl.handleConnectionResult(result, uh, state);
                };
                if (state == HttpConnectionState::SendStreamResponse || state == HttpConnectionState::SendAndReadHeader
                        || state == HttpConnectionState::SendStreamAndReadHeader) {
                    hash<auto> settings = getStreamSendSettings(cinfo.listener);
                    auto log_context = cinfo.cx."log-context";
                    if (log_context instanceof HttpRequestLogContext) {
                        # kept with the operation: a stop removes the entry before the operation's end is reported
                        submit_op = new Priv::HttpResponsePollOperation(op, complete, io_operation_timeout,
                            settings.stream_send_min_rate, settings.stream_send_min_rate_window, log_context);
                    } else {
                        submit_op = new DelegatingPollOperation(op, complete, NOTHING, io_operation_timeout,
                            settings.stream_send_min_rate, settings.stream_send_min_rate_window);
                    }
                } else {
                    submit_op = new DelegatingPollOperation(op, complete);
                }
            }
            hash<SocketPollOperationInfo> submit_info = <SocketPollOperationInfo>{
                "sock": cinfo.sock,
                "spop": submit_op,
                "owner": owner,
                "to": timeout,
                # Force onComplete dispatch for operations with HttpConnectionPollOperationBase
                # or Http3ServerPollOperation — their onComplete overrides may not be detected
                # by findMethod() due to C++/Qore multiple inheritance resolution order
                "has_on_complete": True,
            };
            controller.submit(submit_info, True);  # replace=True since connection key may be reused
            # a connection of a listener removed before this submission is not in the removal's snapshot of the
            # listener's connections, so it is cancelled here, as the removal cancels the others: this check sees the
            # listener removed, or the connection was registered before the snapshot was taken (qore#5991), or both:
            # then both end the connection, without harm, as each step may be repeated (the cancel of an operation
            # that has ended is ignored, the timer of a delayed response is canceled by the one that removes its
            # entry, and a flush of the callbacks waits for one that runs and discards those that have not started,
            # of which none is left after the cancel; qore#9154).
            # An operation that ends the connection - the send of its last response, or the close after it - is
            # left to finish: a request that returns after the removal is answered and its connection closed (see
            # handleRequestResult()).  A response whose request returned just before the removal is sent with an
            # operation that keeps the connection, and is canceled with it, as the removal cancels the operations of
            # the connections that it finds
            if (have_removed_listeners && cinfo.listener && cinfo.state != HttpConnectionState::LingeringClose
                    && cinfo.state != HttpConnectionState::SendStreamResponse && listenerRemoved(cinfo.listener)) {
                logRequest(cinfo, LoggerLevel::DEBUG,
                    "connection %s submitted after its listener was removed; ending it", uh);
                try {
                    controller.cancelByOwner(owner);
                } catch () {
                    # ignore errors for an operation that has already ended
                }
                cancelDelayedResponses((uh,));
            }
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::ERROR,
                "Failed to submit connection op for %s (state=%y): %s",
                uh, cinfo.state, log_get_masked_exception_summary(ex));
            # the operation of an HTTP/3 listener is that of all its sessions: the listener goes on with a new one
            if (cinfo.stream_op instanceof Http3ServerPollOperation) {
                handleH3OperationError(get_object_unique_hash(cinfo.sock), cinfo.stream_op,
                    log_get_masked_exception_code(ex), log_get_masked_exception_desc(ex), uh);
                return;
            }
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            # Do not close shared UDP socket for HTTP/3 connections
            if (cinfo.state != HttpConnectionState::Http3
                    && cinfo.state != HttpConnectionState::Http3Sending) {
                try { cinfo.sock.close(); } catch () {}
            }
            endConnectionSseStream(uh, cinfo);
        }
    }

    #! Handles the result of a completed connection poll operation
    /** Called by the onComplete callback of connection-phase poll operations (SSL handshake,
        header read, idle wait, keep-alive, WebSocket, SSE, HTTP/2, etc.) when the operation
        completes, times out, or encounters an error. This method:
        -# If the operation was canceled, closes the socket and removes the connection; the operation of an HTTP/3
           listener that was canceled with an error, or while the listener goes on, is handled as one that failed (see
           handleCanceledH3Operation())
        -# If the connection has been removed (e.g. during shutdown), returns immediately
        -# On error, handles state-specific error recovery (e.g. SSE timeout resubmission)
           and delegates to @ref handleConnectionError() for fatal errors
        -# On success, dispatches to the appropriate state handler based on \a orig_state:
           - \c Idle: checks for timeout, data, or close via @ref handleIdleTimeout(),
             @ref handleIdleDataReady(), @ref handleConnectionClosed()
           - \c KeepAlive: checks for timeout, headers ready, or close
           - \c ReadHeader / \c SendAndReadHeader: processes completed headers
           - \c SslHandshake: starts header reading after successful handshake
           - \c Sse / \c WebSocket / \c Http2 / \c Http3: delegates to streaming handlers

        @param result the poll result containing completion status or error information
        @param uh the unique hash identifying the connection socket
        @param orig_state the @ref HttpConnectionState that was active when the operation
            was submitted; used to dispatch to the correct handler

        @note This method runs on an async callback dispatcher worker and must not block.
    */
    handleConnectionResult(hash<SocketPollResultInfo> result, string uh,
            string orig_state) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (!result) {
            logIntern(LoggerLevel::ERROR, "handleConnectionResult: null result for %s state=%y", uh,
                orig_state);
            return;
        }
        # the operation of an HTTP/3 listener is that of all its sessions, and its socket is the listener's
        if (result.canceled && !result.ex && result.spop instanceof Http3ServerPollOperation) {
            handleCanceledH3Operation(result.spop, uh);
            return;
        }
        # the canceled result of an HTTP/3 listener's operation with an error is a failure of the operation, which is
        # handled below: the listener goes on with another one (see handleQuicAcceptResult())
        if (result.canceled && !(result.ex && result.spop instanceof Http3ServerPollOperation)) {
            # Close the socket so the remote peer detects the disconnection
            *hash<HttpActiveConnectionInfo> cancel_cinfo;
            {
                AutoWriteLock al(m_pin);
                cancel_cinfo = remove connections{uh};
            }
            logRequest(getOperationLogContext(result.spop, orig_state, cancel_cinfo), LoggerLevel::DEBUG,
                "connection op canceled: %s state=%y", uh, orig_state);
            if (cancel_cinfo && cancel_cinfo.sock) {
                try {
                    cancel_cinfo.sock.close();
                } catch () {
                    # ignore close errors
                }
            }
            if (cancel_cinfo.after_send && orig_state == HttpConnectionState::SendStreamResponse) {
                dispatchResponseSendResult(cancel_cinfo.target, cancel_cinfo.after_send,
                    HttpAsyncSocketIoController::isResponseSent(cancel_cinfo));
            }
            # an SSE stream whose operation was canceled (by the removal of its listener) has ended, as have the
            # streams of a canceled HTTP/2 connection
            if (cancel_cinfo) {
                notifyH2StreamsEnded(cancel_cinfo.stream_op);
                endConnectionSseStream(uh, cancel_cinfo);
            }
            return;
        }

        # test hook (a debug build of the library only): another thread can close the connection here
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_conn_update_hook
                && orig_state == HttpConnectionState::SendStreamResponse) {
            callConnectionUpdateHook("response-written", uh);
        }

        *hash<HttpActiveConnectionInfo> cinfo;
        {
            AutoReadLock al(m_pin);
            cinfo = connections{uh};
        }

        if (!cinfo) {
            # the code that removed the entry has reported the response (see reportSentResponses())
            logRequest(getOperationLogContext(result.spop, orig_state), LoggerLevel::DEBUG,
                "connection gone for %s during %y callback", uh, orig_state);
            return;
        }
        # what follows is about the request of the entry only while its response is being sent
        if (cinfo.cx."log-context" instanceof HttpRequestLogContext
                && !getOperationLogContext(result.spop, orig_state, cinfo)) {
            remove cinfo.cx."log-context";
        }

        # the operation of an HTTP/3 listener failed: it is that of all the sessions of the listener, which goes on with
        # a new one; for HTTP/3, cinfo.sock is the listener's UDP socket, which stays open
        if (result.spop instanceof Http3ServerPollOperation) {
            Http3ServerPollOperation h3op = result.spop;
            if (isReplacedH3Operation(get_object_unique_hash(cinfo.sock), h3op)) {
                return;
            }
            if (result.ex || h3op.hasError()) {
                hash<auto> err = result.ex ?? h3op.getError() ?? {};
                handleH3OperationError(get_object_unique_hash(cinfo.sock), h3op,
                    err.err ? log_get_masked_exception_code(err) : "HTTP3-ERROR", log_get_masked_exception_desc(err),
                    uh);
                return;
            }
        }

        if (result.ex) {
            if (orig_state == HttpConnectionState::LingeringClose) {
                # the client did not close its side in time, or the connection failed: the response was sent,
                # so this is no error; the aborted operation has closed the socket
                logIntern(LoggerLevel::DEBUG, "lingering close of %s ended: %s", uh,
                    log_get_masked_exception_summary(result.ex));
                {
                    AutoWriteLock al(m_pin);
                    remove connections{uh};
                }
                try { cinfo.sock.close(); } catch () {}
                return;
            }
            # Handle error — but for SSE, timeouts are expected (periodic polling)
            if (orig_state == HttpConnectionState::Sse
                    && (result.ex.err == "SOCKET-POLL-TIMEOUT"
                        || result.ex.err == "SOCKET-TIMEOUT")) {
                # Resubmit for continued polling
                submitConnectionOp(uh, cinfo);
                return;
            }
            # where and why an HTTP/2 operation closed the connection (qore#7443)
            *string close_reason = result.spop instanceof Http2PollOperation
                ? cast<Http2PollOperation>(result.spop).getCloseReason()
                : NOTHING;
            logRequest(cinfo, LoggerLevel::DEBUG,
                "handleConnectionResult: error for %s state=%y: %s%s",
                uh, orig_state, log_get_masked_exception_summary(result.ex),
                close_reason ? ": " + close_reason : "");
            if (result.spop instanceof Http2PollOperation) {
                recordConnectionClose(uh, "h2", close_reason ?? "the operation failed", result.ex);
            }
            if (orig_state == HttpConnectionState::SendStreamResponse && cinfo.after_send) {
                dispatchResponseSendResult(cinfo.target, cinfo.after_send, False);
            }
            handleConnectionError(uh, cinfo, orig_state, result.ex);
            return;
        }

        # Dispatch based on the state that was active when the operation was submitted
        switch (orig_state) {
            case HttpConnectionState::Idle: {
                HttpIdlePollOperation op = result.spop;
                if (op.timedOut()) {
                    handleIdleTimeout(uh, cinfo);
                } else if (op.hasData()) {
                    handleIdleDataReady(uh, cinfo);
                } else {
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::KeepAlive: {
                # Opt 1: combined idle + header poll operation
                HttpKeepAlivePollOperation op = result.spop;
                if (op.timedOut()) {
                    handleIdleTimeout(uh, cinfo);
                } else if (op.headersReady()) {
                    # Headers fully read — dispatch directly without round-trip
                    *hash<auto> output = op.getOutput();
                    # no header: the connection is closed (see the ReadHeader case)
                    if (!output) {
                        try { cinfo.sock.close(); } catch () {}
                        handleConnectionClosed(uh, cinfo);
                        break;
                    }
                    handleHeaderComplete(uh, cinfo, output);
                } else {
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::ReadHeader: {
                *hash<auto> output = result.spop.getOutput();
                # no header: the operation ended without a request, as for a connection that a draining server closes
                # because it has not sent a byte of a request (qore#5899)
                if (!output) {
                    try { cinfo.sock.close(); } catch () {}
                    handleConnectionClosed(uh, cinfo);
                    break;
                }
                # test hook (a debug build of the library only): another thread can remove the entry here, which
                # handleHeaderComplete() updates or removes (qore#8044); not in handleHeaderComplete() itself, whose
                # optimization the hook's call would cost on every request even where it is folded away
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_conn_update_hook) {
                    callConnectionUpdateHook("header-read", uh);
                }
                handleHeaderComplete(uh, cinfo, output);
                break;
            }
            case HttpConnectionState::Sse: {
                HttpSseStreamPollOperation op = result.spop;
                if (op.isDisconnected()) {
                    handleSseDisconnect(uh, cinfo, op);
                } else {
                    # Re-submit for continued polling (picks up queued events)
                    submitConnectionOp(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::WebSocket: {
                HttpWebSocketPollOperation op = result.spop;
                if (op.goalReached()) {
                    handleWebSocketClose(uh, cinfo, op);
                }
                break;
            }
            case HttpConnectionState::Http2: {
                Http2PollOperation h2op = result.spop;
                if (h2op.goalReached()) {
                    handleHttp2RequestReady(uh, cinfo, h2op);
                } else if (h2op.isClosed() || h2op.hasError()) {
                    handleHttp2ConnectionClosed(uh, cinfo, h2op);
                }
                break;
            }
            case HttpConnectionState::Http2Sending: {
                Http2PollOperation h2op = result.spop;
                if (h2op.goalReached()) {
                    handleHttp2SendComplete(uh, cinfo, h2op);
                } else if (h2op.isClosed() || h2op.hasError()) {
                    handleHttp2ConnectionClosed(uh, cinfo, h2op);
                }
                break;
            }
            case HttpConnectionState::Http3: {
                Http3ServerPollOperation h3op = result.spop;
                if (h3op.goalReached()) {
                    *hash<auto> request = h3op.getOutput();
                    if (request) {
                        # Get listener info by direct key lookup — for HTTP/3,
                        # cinfo.sock IS the shared UDP listener socket
                        hash<HttpListenerInfo> linfo;
                        {
                            AutoReadLock al(m_pin);
                            string lkey = get_object_unique_hash(cinfo.sock);
                            linfo = listeners{lkey};
                        }
                        if (linfo) {
                            handleHttp3Request(linfo, h3op, request, cinfo.sock, uh);
                        }
                    } else {
                        # No request, continue reading
                        h3op.continueReading();
                        hash<HttpActiveConnectionInfo> new_cinfo;
                        {
                            AutoWriteLock al(m_pin);
                            if (!connections.hasKey(uh)) {
                                return;
                            }
                            hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                            conn_info.stream_op = h3op;
                            conn_info.state = HttpConnectionState::Http3;
                            new_cinfo = putConnUnlocked(uh, conn_info);
                        }
                        submitConnectionOp(uh, new_cinfo);
                    }
                } else if (h3op.isClosed()) {
                    # the end of the operation, also if code that runs here (the log or a listener) cancels the thread;
                    # the last of these runs first (see handleHttp2ConnectionClosed())
                    on_exit defer_thread_cancel(sub () {
                        signalPersistentQueuesForPrefix(uh + ":");
                        {
                            AutoWriteLock al(m_pin);
                            remove connections{uh};
                            remove sse_streams{uh};
                        }
                        # the operation of a draining listener ends when its sessions are drained (qore#5899); for
                        # HTTP/3, cinfo.sock is the listener's UDP socket
                        endH3Operation(get_object_unique_hash(cinfo.sock));
                    });
                    # Notify stream listeners (e.g., WebSocketStreamProcessor) so
                    # handler threads blocked in stream_done.waitForZero() wake up
                    on_exit notifyStreamsClosed(h3op);
                    # why the listener's operation ended (qore#7443)
                    *hash<auto> h3err = h3op.getError();
                    logIntern(LoggerLevel::DEBUG, "HTTP/3 connection closed: %y%s", uh,
                        h3err ? sprintf(" (%s)", log_get_masked_exception_summary(h3err)) : "");
                    recordConnectionClose(uh, "h3", "the HTTP/3 listener's operation ended", h3err);
                }
                break;
            }
            case HttpConnectionState::Http3Sending: {
                Http3ServerPollOperation h3op = result.spop;
                if (h3op.goalReached()) {
                    # Send complete, go back to reading
                    h3op.startReadNextRequest();
                    hash<HttpActiveConnectionInfo> new_cinfo;
                    {
                        AutoWriteLock al(m_pin);
                        if (!connections.hasKey(uh)) {
                            return;
                        }
                        hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                        conn_info.stream_op = h3op;
                        conn_info.state = HttpConnectionState::Http3;
                        new_cinfo = putConnUnlocked(uh, conn_info);
                    }
                    submitConnectionOp(uh, new_cinfo);
                } else if (h3op.isClosed() || h3op.hasError()) {
                    # also if the log cancels the thread
                    on_exit defer_thread_cancel(sub () {
                        {
                            AutoWriteLock al(m_pin);
                            remove connections{uh};
                            remove sse_streams{uh};
                        }
                        # the operation of a draining listener has ended (qore#5899)
                        endH3Operation(get_object_unique_hash(cinfo.sock));
                    });
                    logIntern(LoggerLevel::DEBUG, "HTTP/3 send error: %y", uh);
                }
                break;
            }
            case HttpConnectionState::SendAndReadHeader: {
                # Fused send+idle+read header operation
                AbstractPollOperation fused_op = result.spop;
                string state = fused_op.getState();
                if (state == "header-complete") {
                    # Headers fully read — dispatch to handler
                    hash<auto> output = fused_op.getOutput();
                    handleHeaderComplete(uh, cinfo, output);
                } else if (state == "timeout") {
                    # Idle timeout expired
                    handleIdleTimeout(uh, cinfo);
                } else {
                    # Error or unexpected state — close connection
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::SendStreamAndReadHeader: {
                # Fused InputStream stream send + idle + read header operation
                AbstractPollOperation fused_op = result.spop;
                string state = fused_op.getState();
                if (state == "stream-complete") {
                    # Headers fully read — dispatch to handler
                    hash<auto> output = fused_op.getOutput();
                    handleHeaderComplete(uh, cinfo, output);
                } else if (state == "timeout") {
                    # Idle timeout expired
                    handleIdleTimeout(uh, cinfo);
                } else {
                    # Error or unexpected state — close connection
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::SendStreamResponse: {
                # Async response send completed
                AbstractPollOperation send_op = result.spop;
                string state = send_op.getState();
                if (state == "stream-complete" || state == "sent") {
                    # Check if there's a pending streaming operation to start
                    # (SSE/WS headers were sent; now start the streaming op)
                    if (cinfo.pending_stream_op) {
                        # test hook (a debug build of the library only): another thread can remove the entry here
                        # (qore#8044)
                        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_conn_update_hook) {
                            callConnectionUpdateHook("stream-start", uh);
                        }
                        hash<HttpActiveConnectionInfo> new_cinfo;
                        {
                            AutoWriteLock al(m_pin);
                            # the entry is gone if it was removed after it was read above: the close of the listener's
                            # connections (which HttpServer runs again once the listener's requests have ended) or a
                            # stop of the controller took it, closed the socket and ended the stream, which is not
                            # started then (qore#8044)
                            if (!connections.hasKey(uh)) {
                                return;
                            }
                            hash<HttpActiveConnectionInfo> upd =
                                cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                            upd.state = cinfo.pending_stream_type;
                            upd.stream_op = cinfo.pending_stream_op;
                            remove upd.pending_stream_type;
                            remove upd.pending_stream_op;
                            new_cinfo = putConnUnlocked(uh, upd);
                        }
                        submitConnectionOp(uh, new_cinfo);
                        # Wake the socket to flush any data queued during
                        # header send (SSE events, WS frames)
                        wakeSocketIfPresent(cinfo.sock, uh, "HTTP/1.1 stream start",
                            new_cinfo);
                    } else if (cinfo.after_send || cinfo.return_to_idle_after_send) {
                        # the response has been written; report it, then keep the connection if the response
                        # allows it; the callback is missing if it was refused (see writeResponseEntry())
                        if (cinfo.after_send) {
                            dispatchResponseSendResult(cinfo.target, cinfo.after_send, True);
                        }
                        # test hook (a debug build of the library only): the server or the listener can start to
                        # drain here
                        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_conn_update_hook) {
                            callConnectionUpdateHook("response-sent", uh);
                        }
                        if (cinfo.return_to_idle_after_send && cinfo.sock.isOpen()) {
                            addIdleConnection(cinfo.sock, cinfo.listener, cinfo.cx, cinfo.target, cinfo.ttl);
                        } else {
                            lingeringClose(uh, cinfo.sock, cinfo.listener, cinfo.cx, cinfo.target, cinfo.ssl);
                        }
                    } else {
                        # No pending streaming — the response is complete; close the connection
                        lingeringClose(uh, cinfo.sock, cinfo.listener, cinfo.cx, cinfo.target, cinfo.ssl);
                    }
                } else {
                    # Error or unexpected state — close connection
                    if (cinfo.after_send) {
                        dispatchResponseSendResult(cinfo.target, cinfo.after_send, False);
                    }
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            case HttpConnectionState::LingeringClose: {
                # the operation closed the socket
                hash<LingeringCloseInfo> info = result.spop.getOutput();
                logIntern(LoggerLevel::DEBUG, "lingering close of %s complete: discarded %d byte%s; peer closed: %y; "
                    "discard limit reached: %y", uh, info.discarded, info.discarded == 1 ? "" : "s",
                    info.peer_closed, info.max_discard_reached);
                {
                    AutoWriteLock al(m_pin);
                    remove connections{uh};
                }
                # test hook (a debug build of the library only, qore#6967)
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_lingering_close_hook) {
                    try {
                        dbg_lingering_close_hook(self, uh);
                    } catch (hash<ExceptionInfo> ex) {
                    }
                }
                break;
            }
            case HttpConnectionState::ReadBody: {
                # Async H1 body read completed
                AbstractPollOperation body_op = result.spop;
                if (body_op.goalReached()) {
                    *binary part = body_op.getOutput();
                    if (part && !cinfo.pending_body && part.size() == cinfo.pending_body_size) {
                        # the whole body, in the time of its first part: dispatch to handler with full request
                        try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
                        handleBodyComplete(uh, cinfo, part);
                    } else {
                        # a part of the body has arrived: read on
                        readNextBodyPart(uh, cinfo, part);
                    }
                } else {
                    # Error reading body — close connection
                    try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
                    handleConnectionClosed(uh, cinfo);
                }
                break;
            }
            default: {
                logIntern(LoggerLevel::ERROR, "Unhandled connection state %y for %y", orig_state, uh);
                handleConnectionClosed(uh, cinfo);
                break;
            }
        }
    }

    #! Closes an HTTP/1.x connection after its last response, which a handler thread sent, with a lingering close
    /** For connections that a handler thread owns while it sends the response, such as a persistent connection's
        dedicated thread; see @ref lingeringClose() for the procedure.

        @param sock the connection's socket; the response must have been sent completely
        @param listener the listener that accepted the connection
        @param cx the connection context
        @param target the callback target

        @since HttpServerAsyncIo 1.0
    */
    closeConnection(Socket sock, *HttpServer::HttpListenerInterface listener, hash<auto> cx,
            HttpAsyncTarget target) {
        lingeringClose(get_object_unique_hash(sock), sock, listener, cx, target, sock.isSecure());
    }

    #! Closes an HTTP/1.x connection after its last response so that the client can read the response
    /** Closing a TCP connection with unread data from the client, such as the rest of a request body that the server
        did not read, a pipelined request, or the remainder of an HTTP/2 connection preface, makes the system reset
        the connection, and the reset can make the client discard the response before reading it.  This method
        instead shuts down the sending side, so the client receives the end of the stream after the response, and
        discards what the client sends until it closes its side, the lingering close timeout expires, or the server
        stops; then the socket is closed.

        @param uh the connection's unique hash
        @param sock the connection's socket; the response must have been sent completely
        @param listener the listener that accepted the connection
        @param cx the connection context
        @param target the callback target
        @param ssl True if the connection is secure

        @see @ref Qore::Socket::startPollLingeringClose() "Socket::startPollLingeringClose()"
    */
    private lingeringClose(string uh, Socket sock, *HttpServer::HttpListenerInterface listener, hash<auto> cx,
            HttpAsyncTarget target, bool ssl) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (getLingeringCloseTimeout() <= 0s || !sock.isOpen()) {
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { sock.close(); } catch () {}
            return;
        }
        # the response has been sent
        if (cx."log-context" instanceof HttpRequestLogContext) {
            remove cx."log-context";
        }
        AbstractPollOperation op;
        try {
            op = sock.startPollLingeringClose();
        } catch (hash<ExceptionInfo> ex) {
            # the connection is gone
            logIntern(LoggerLevel::DEBUG, "lingering close of %s not started: %s", uh,
                log_get_masked_exception_summary(ex));
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { sock.close(); } catch () {}
            return;
        }
        hash<HttpActiveConnectionInfo> cinfo;
        {
            AutoWriteLock al(m_pin);
            auto new_entry3 = <HttpActiveConnectionInfo>{
                "sock": sock,
                "listener": listener,
                "cx": cx,
                "target": target,
                "state": HttpConnectionState::LingeringClose,
                "stream_op": op,
                "ssl": ssl,
            };
            cinfo = putConnUnlocked(uh, new_entry3);
        }
        submitConnectionOp(uh, cinfo);
    }

    #! Sends an InputStream response body that the I/O thread cannot send in this handler-pool thread (see
    #! handleRequestResult()), then keeps the connection or closes it
    /** A method of its own, so that the frame of handleRequestResult(), which every request's result goes through, has
        no slots for this case (qore#8116)

        @param uh the connection's unique hash
        @param sock the connection's socket
        @param linfo the connection (hash<HttpActiveConnectionInfo>)
        @param cx the connection's context
        @param result the request's result, with its InputStream body
        @param target the connection's async target; nullable, so that a target that another thread deleted before
        this call is no value here (qore#7760) instead of an exception of the call, and the response is sent as when
        the stream deletes it
        @param after_send the holder of the result's after_send callback, if it has one
        @param close_delimited @ref True if the body is delimited by the close of the connection
    */
    private:internal sendStreamedResponse(string uh, Socket sock, auto linfo, hash<auto> cx,
            hash<HttpRequestResultInfo> result, *HttpAsyncTarget target, *Priv::HttpAfterSendHolder after_send,
            bool close_delimited) {
        string status_msg = result.status_message ?? "Unknown";
        timeout send_timeout = result.send_timeout ?? 30s;
        InputStream is = result.input_stream;
        try {
            is.reassignThread();
            HttpServer::http_send_streamed_response(sock, result.code, status_msg, result.hdr ?? {},
                auto sub () { return is.read(65536); }, send_timeout);
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cx."log-context", LoggerLevel::ERROR,
                "HTTP/1.x stream send error for %y: %s", uh, log_get_masked_exception_summary(ex));
            try { is.unassignThread(); } catch () {}
            try { sock.close(); } catch () {}
            # the stream's code can have deleted the target (see below, qore#8116)
            if (!target) {
                endStreamedResponseOfDeletedTarget(uh, sock, linfo, cx, after_send, False);
                return;
            }
            notifyResponseSent(target, after_send, False);
            return;
        }
        try { is.unassignThread(); } catch () {}
        remove result.input_stream;
        # the stream's code (read() runs Qore code in this thread) can have deleted the target, which is no value
        # for its class type then (qore#7760): the response was sent, and the connection ends cleanly (qore#8116)
        if (!target) {
            endStreamedResponseOfDeletedTarget(uh, sock, linfo, cx, after_send, True);
            return;
        }
        notifyResponseSent(target, after_send, True);

        # Response fully sent.  Either keep-alive or close.
        if (result.close || close_delimited || !result.return_to_idle || !sock.isOpen()) {
            lingeringClose(uh, sock, linfo.listener, cx, target, linfo.ssl ?? False);
            return;
        }
        timeout ttl = result.ttl ?? DefaultIdleTimeout;
        addIdleConnection(sock, linfo.listener, cx, target, ttl);
        return;
    }

    #! Returns the maximum time to wait for an HTTP/1.x client to close its side after the last response
    private date getLingeringCloseTimeout() {
        timeout to = pool_opts.lingering_close_timeout ?? DefaultLingeringCloseTimeout;
        return milliseconds(to);
    }

    #! Handles connection errors
    private handleConnectionError(string uh, hash<HttpActiveConnectionInfo> cinfo,
            string state, hash<ExceptionInfo> ex) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # the operation of a draining HTTP/3 listener has ended (qore#5899): its token is released when the error has
        # been handled; for HTTP/3, cinfo.sock is the listener's UDP socket
        on_exit if (state == HttpConnectionState::Http3 || state == HttpConnectionState::Http3Sending) {
            endH3Operation(get_object_unique_hash(cinfo.sock));
        }
        @debug {
            if (asyncio_trace) {
                logRequest(cinfo, LoggerLevel::INFO,
                    "connection error: state=%y conn=%y err=%s",
                    state, uh, log_get_masked_exception_summary(ex));
            }
        }

        if (state == HttpConnectionState::ReadBody) {
            try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
        }

        # a failed write (EPIPE/ECONNRESET/peer close) of a half-closed body 400 response produces no error in the log
        # (qore#10277)
        if (state == HttpConnectionState::SendStreamResponse && cinfo.suppress_send_error_log
                && (ex.err == "SOCKET-SEND-ERROR" || ex.err == "SOCKET-SSL-ERROR" || ex.err == "SOCKET-CLOSED")) {
            logRequest(cinfo, LoggerLevel::DEBUG,
                "Suppressing send error on half-closed 400 response for %y: %s", uh,
                log_get_masked_exception_summary(ex));
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { cinfo.sock.close(); } catch () {}
            return;
        }

        if ((state == HttpConnectionState::Idle || state == HttpConnectionState::KeepAlive
                || state == HttpConnectionState::ReadHeader
                || state == HttpConnectionState::SendAndReadHeader
                || state == HttpConnectionState::Http2Sending
                || state == HttpConnectionState::Http3
                || state == HttpConnectionState::Http3Sending)
            && ex.err == "SOCKET-HTTP-ERROR"
            && ex.desc =~ /remote end closed connection/) {
            logRequest(cinfo, LoggerLevel::DEBUG, "Connection closed by peer during read: %y", uh);
            handleConnectionClosed(uh, cinfo);
            return;
        }

        # an HTTP/1.x request header or chunked body trailer larger than the limit of the socket is answered with 431
        # (Request Header Fields Too Large), and the connection is closed, as the rest of the request cannot be framed
        # (qore#6867)
        if ((state == HttpConnectionState::Idle || state == HttpConnectionState::KeepAlive
                || state == HttpConnectionState::ReadHeader
                || state == HttpConnectionState::SendAndReadHeader)
            && ex.err == "HTTP-HEADER-TOO-LARGE"
            && cinfo.sock.isOpen()) {
            logRequest(cinfo, LoggerLevel::WARN,
                "HTTP request header received on %s is too large: %s; answering with 431 "
                "(Request Header Fields Too Large)", uh, log_get_masked_exception_summary(ex));
            if (sendBadRequest(uh, cinfo, ex.desc, 431, "Request Header Fields Too Large")) {
                return;
            }
        }

        # a request body that did not arrive in time (see RequestBodyBound) is answered with 408 (Request Timeout)
        if (state == HttpConnectionState::ReadBody
            && (ex.err == "SOCKET-POLL-TIMEOUT" || ex.err == "SOCKET-TIMEOUT")
            && cinfo.sock.isOpen()) {
            if (refuseSlowBody(uh, cinfo, ex)) {
                return;
            }
        }

        # an HTTP/1.x request whose body has a transfer coding other than chunked is answered with 501 (Not
        # Implemented), and the connection is closed, as its body cannot be framed (RFC 9112 section 6.1)
        if ((state == HttpConnectionState::Idle || state == HttpConnectionState::KeepAlive
                || state == HttpConnectionState::ReadHeader
                || state == HttpConnectionState::SendAndReadHeader)
            && ex.err == "HTTP-UNSUPPORTED-TRANSFER-CODING"
            && cinfo.sock.isOpen()) {
            logRequest(cinfo, LoggerLevel::WARN,
                "HTTP request received on %s with an unsupported transfer coding: %s; "
                "answering with 501 (Not Implemented)", uh, log_get_masked_exception_summary(ex));
            if (sendBadRequest(uh, cinfo, ex.desc, 501, "Not Implemented")) {
                return;
            }
        }

        # an HTTP/1.x request header that cannot be read, such as one with a NUL character, is answered with 400
        # (Bad Request), as RFC 9112 requires, and the connection is closed, as the rest of the request cannot be
        # framed; before, the connection was closed without a response
        if ((state == HttpConnectionState::Idle || state == HttpConnectionState::KeepAlive
                || state == HttpConnectionState::ReadHeader
                || state == HttpConnectionState::SendAndReadHeader)
            && ex.err == "SOCKET-HTTP-ERROR"
            && cinfo.sock.isOpen()) {
            # the target's error callback closes the socket, so the bad request is logged here
            logRequest(cinfo, LoggerLevel::WARN,
                "invalid HTTP request header received on %s: %s; answering with 400 (Bad "
                "Request)", uh, log_get_masked_exception_summary(ex));
            if (sendBadRequest(uh, cinfo, ex.desc)) {
                return;
            }
        }

        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
        }

        # the responses still watched on a failed HTTP/2 connection were not sent
        if (cinfo.stream_op instanceof Http2PollOperation) {
            cast<Http2PollOperation>(cinfo.stream_op).failResponseSendWatches();
        }

        dispatchOnError(cinfo.target, cinfo.sock, ex, cinfo.listener, cinfo.cx, uh, "connection error");
        # Do not close shared UDP socket for HTTP/3 connections
        if (state != HttpConnectionState::Http3 && state != HttpConnectionState::Http3Sending) {
            try { cinfo.sock.close(); } catch () {}
        }
        # an SSE stream that ends with an error (or whose response headers could not be sent) has ended, as have the
        # streams of a failed HTTP/2 connection
        notifyH2StreamsEnded(cinfo.stream_op);
        endConnectionSseStream(uh, cinfo);
    }

    #! Answers an HTTP/1.x request whose header could not be read with 400 (Bad Request), 431 (Request Header Fields Too Large) or 501 (Not Implemented), then closes the connection
    /** @param uh the connection's unique hash
        @param cinfo the connection
        @param desc why the header could not be read; sent as the body of the response
        @param code the status code of the response
        @param reason the reason phrase of the response
        @param silent_send_error if @ref True, a response that cannot be sent is not logged as an error

        @return @ref True if the response is being sent; the connection is closed after it is sent, with a lingering
        close; @ref False if the response could not be started, in which case the caller closes the connection
    */
    private bool sendBadRequest(string uh, hash<HttpActiveConnectionInfo> cinfo, string desc, int code = 400,
            string reason = "Bad Request", bool silent_send_error = False) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AbstractPollOperation op;
        try {
            op = cinfo.sock.startPollSendHttpResponse(code, reason, "1.1", {
                "Content-Type": "text/plain;charset=utf-8",
                "Connection": "close",
            }, desc + "\n");
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::DEBUG, "%d response to %s not started: %s", code, uh,
                log_get_masked_exception_summary(ex));
            return False;
        }
        # with no pending stream and no callback after the response, the connection is closed once it is sent
        hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
            "sock": cinfo.sock,
            "conn_slot": cinfo.conn_slot,
            "listener": cinfo.listener,
            "cx": cinfo.cx,
            "target": cinfo.target,
            "state": HttpConnectionState::SendStreamResponse,
            "stream_op": op,
            "ssl": cinfo.ssl,
            "return_to_idle_after_send": False,
            "suppress_send_error_log": silent_send_error,
        };
        {
            AutoWriteLock al(m_pin);
            new_cinfo = putConnUnlocked(uh, new_cinfo);
        }
        submitConnectionOp(uh, new_cinfo);
        return True;
    }

    #! Refuses an HTTP/1.1 request whose listener's dispatch Counter was deleted (qore#8005)
    /** A deleted object is no value for its class type (qore#7760): the request cannot be counted, so a stop of its
        listener could not wait for it, and it is not dispatched.  The error is logged, and the request is answered
        with 503 (Service Unavailable), after which the connection is closed; raises no exception

        @param uh the connection's unique hash
        @param cinfo the connection, whose entry was removed
        @param close_sock @ref True to answer and close the connection (not the shared UDP socket of an HTTP/3
        listener)
    */
    private refuseUncountedDispatch(string uh, hash<HttpActiveConnectionInfo> cinfo, bool close_sock) {
        logRequest(cinfo, LoggerLevel::ERROR,
            "the dispatch Counter of the listener of %y was deleted: the request is "
            "refused", uh);
        if (!close_sock) {
            return;
        }
        bool sent;
        try {
            sent = sendBadRequest(uh, cinfo,
                "the request cannot be dispatched: its listener's dispatch Counter was deleted", 503,
                "Service Unavailable");
        } catch () {
            # the response could not be started or submitted (or a log appender raised an exception): the connection
            # is closed below
        }
        if (!sent) {
            try { cinfo.sock.close(); } catch () {}
        }
    }

    #! Refuses an HTTP/1.1 request that was not counted (see refuseUncountedDispatch()), also when the controller was
    #! deleted; static, as no method of a deleted controller can be called
    /** A dispatch that waited for the controller's lock while another thread deleted the controller takes the lock
        after the members were freed, and the read of the controller's state raises OBJECT-ALREADY-DELETED
        (qore#8166): the request cannot be counted.  The stop of the deleted controller closed the connection; it is
        closed here again, without the controller, and the caller raises the original exception, which the async I/O
        controller logs: the deleted controller cannot log it

        @param ctrl the controller; no value if it was deleted (a deleted object is no value for its class type)
        @param uh the connection's unique hash
        @param cinfo the connection, whose entry was removed
        @param close_sock @ref True to answer and close the connection (not the shared UDP socket of an HTTP/3
        listener)

        @return @ref True if the controller was deleted (before the call or while it ran): the caller raises the
        original exception; @ref False if the request was refused by the controller
    */
    private:internal static bool refuseUncountedDispatchOf(*HttpAsyncSocketIoController ctrl, string uh,
            hash<HttpActiveConnectionInfo> cinfo, bool close_sock) {
        if (ctrl) {
            try {
                ctrl.refuseUncountedDispatch(uh, cinfo, close_sock);
                return False;
            } catch () {
                # the method raises no exception of its own: another thread deleted the controller meanwhile
            }
        }
        if (close_sock) {
            # a socket that was deleted is no value (qore#7760), and needs no close
            try { cinfo.sock.close(); } catch () {}
        }
        return True;
    }

    #! Handles header read completion
    private handleHeaderComplete(string uh, hash<HttpActiveConnectionInfo> cinfo, hash<auto> output) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # a draining server answers the request and closes the connection: the handler's own response (one that it
        # sends itself, too) says so (RFC 9112 section 9.6); also a draining listener (qore#7692)
        if (draining && drainsConn(cinfo.listener)) {
            output.info.close = True;
        }
        # the request gets an object for its log value; that of the last request of the connection is not kept
        if (log_callback || cinfo.cx."log-context") {
            cinfo.cx = getRequestContext(cinfo.cx);
        }
        string dispatch_uh = uh;
        Socket dispatch_sock = cinfo.sock;
        HttpAsyncTarget dispatch_target = cinfo.target;
        *HttpServer::HttpListenerInterface dispatch_listener = cinfo.listener;
        hash<auto> dispatch_cx = cinfo.cx;
        bool dispatch_ssl = cinfo.ssl;
        string dispatch_state = cinfo.state;
        timeout dispatch_ttl = cinfo.ttl;
        *HttpKeepAlivePollOperation dispatch_keep_alive_op = cinfo.keep_alive_op;
        hash<HttpActiveConnectionInfo> dispatch_cinfo = <HttpActiveConnectionInfo>{
            "sock": dispatch_sock,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "target": dispatch_target,
            "state": dispatch_state,
            "ttl": dispatch_ttl,
            "keep_alive_op": dispatch_keep_alive_op,
            "ssl": dispatch_ssl,
        };

        # the key of an HTTP/1.1 connection's entry is the unique hash of its socket (see addIdleConnection() and
        # handleAcceptComplete()), which this request's persistent queue is keyed by too (see
        # routeRequestToPersistentQueue()): no pseudo-method call per request (qore#8144)
        @assert(dispatch_uh == get_object_unique_hash(dispatch_sock));
        output.info = addPersistentQueueClosures(output.info, dispatch_uh);
        hash<HttpConnectionInfo> conn_info = <HttpConnectionInfo>{
            "sock": dispatch_sock,
            "hdr": output.hdr,
            "header_info": output.info,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "keep_alive": True,
            "ssl": dispatch_ssl,
        };

        logRequest(cinfo, LoggerLevel::DEBUG, "Header complete for keep-alive: %y", dispatch_uh);

        # Check if H1 request body should be read by I/O controller
        # Only pre-read Content-Length bodies — NOT chunked. Chunked encoding
        # is designed for streaming; handlers (AbstractStreamRequest) read
        # chunked data incrementally via callbacks. Pre-reading would consume
        # the data before the handler can process it.
        # Expect: 100-continue requests fall through to the handler (which sends
        # 100-continue and reads the body synchronously) to avoid a round-trip.
        # A body larger than DefaultBodyStreamThreshold is not pre-read either: the request is dispatched on its
        # headers, and the body is read on the handler thread, as a stream in parts by a stream handler that wants
        # it, whole otherwise, so that the memory that a stream handler needs for a large body is bounded
        # (qore#7308); a small body is pre-read so that it does not hold a handler thread while it arrives.
        auto length_field;
        if (!output.info.http2 && !output.info.http3) {
            # the length is parsed as the server does (digits only): a value read differently here would pre-read a
            # body that the handler does not expect, or none that it waits for; an invalid length is left to the
            # handler, which refuses the request
            length_field = http_get_field(output.hdr, "content-length");
            *int content_length = HttpServer::http_parse_content_length(length_field);
            bool has_expect = (http_get_list_field(output.hdr, "expect") =~ /100-continue/i);
            bool pre_read_body = (content_length > 0 && content_length <= HttpServer::DefaultBodyStreamThreshold);
            # while the bodies that are read here have no room left, the request gets a handler thread, which checks the
            # login before it reads the body
            if (pre_read_body && pending_bodies.full) {
                pre_read_body = False;
            }
            if (pre_read_body) {
                # a body over the limit is not read: the request is refused on its headers, also when the client waits
                # for the answer before it sends the body
                int max_body = dispatch_sock.getMaxChunkedBodySize();
                pre_read_body = (!max_body || content_length <= max_body);
            }

            if (pre_read_body && !has_expect) {
                try {
                    softint cl = content_length;
                    # keep the socket open on a clean peer read-EOF during the HTTP/1.1 body read so we can answer
                    # a half-closed incomplete body with 400 Bad Request before closing (qore#10277)
                    dispatch_sock.setKeepOpenOnPeerEof(True);
                    # the body is read as it arrives, and must arrive in time (see RequestBodyBound), so that a slow
                    # client is not refused as long as it sends; most bodies arrive at once, and only another one needs
                    # a PendingRequestBody
                    AbstractPollOperation body_op = dispatch_sock.startPollRecvAvailableBinary(cl);
                    # Stay in controller tracking — socket is managed during body read
                    hash<HttpActiveConnectionInfo> new_cinfo;
                    {
                        AutoWriteLock al(m_pin);
                        # a connection whose listener's connections were closed is not registered again (qore#7692)
                        if (have_removed_listeners && connectionRefusedUnlocked(dispatch_uh, dispatch_sock)) {
                            try { dispatch_sock.setKeepOpenOnPeerEof(False); } catch () {}
                            return;
                        }
                        hash<HttpActiveConnectionInfo> upd =
                            cast<hash<HttpActiveConnectionInfo>>(connections{dispatch_uh});
                        upd.state = HttpConnectionState::ReadBody;
                        upd.stream_op = body_op;
                        upd.cx = dispatch_cx;
                        upd.pending_hdr = output.hdr;
                        upd.pending_header_info = output.info;
                        # of the previous request on the connection
                        remove upd.pending_body;
                        upd.pending_body_size = cl;
                        upd.pending_body_start = clock_get_monotonic_us() / 1000;
                        upd.pending_body_wait = HttpServer::PendingRequestBody::getLimits(cinfo.listener).wait;
                        new_cinfo = putConnUnlocked(dispatch_uh, upd);
                    }
                    submitConnectionOp(dispatch_uh, new_cinfo);
                    return;
                } catch (hash<ExceptionInfo> ex) {
                    try { dispatch_sock.setKeepOpenOnPeerEof(False); } catch () {}
                    # the cast of the entry raises an exception if the entry was removed after it was read: a stop of
                    # the controller, or the close of the listener's connections, took it; the connection is gone,
                    # and its request is not dispatched (qore#8044).  The entry is tested here, on the error path, so
                    # that the request path pays nothing for it
                    if (connectionGone(dispatch_uh, dispatch_sock)) {
                        return;
                    }
                    logRequest(cinfo, LoggerLevel::ERROR, "Error starting body read for %y: %s",
                        dispatch_uh, log_get_masked_exception_summary(ex));
                    # Fall through to normal dispatch — handler will read body
                }
            }
        }

        if (routeRequestToPersistentQueue(dispatch_uh, conn_info)) {
            return;
        }

        # Remove from our tracking; the dispatch is counted until it ends (see endDispatch())
        # the Counter that counts this dispatch, which the controller replaces when it is restarted (see start())
        Counter dispatch_counter;
        int dispatch_slot_id = 0;
        # the dispatch is counted in the try of the inline request, whose catch refuses a request that cannot be
        # counted, which it tells by the lock that is still held or by dispatch_counter with no value: a try of its
        # own, or a local to tell it, would cost every request (qore#8005)
        bool handled1;
        try {
            # the lock is released below, or by the catch, if an exception is raised while it is held: an
            # AutoWriteLock in a block of the try would cost every request (qore#8005)
            m_pin.writeLock();
            # while draining, the dispatch keeps the drain token of the connection's entry: a drain that started
            # after the entry was read for this dispatch gave the token to the entry, not to the copy that the
            # dispatch was made from
            if (draining) {
                dispatch_cinfo.drain_token = connections{dispatch_uh}.drain_token;
            }
            # a request whose connection's entry is gone (a stop of the controller removed it after it was read for
            # this dispatch, qore#8128), or of a listener whose connections were closed (qore#7692), is not dispatched
            if (have_removed_listeners && dispatchRefusedUnlocked(cinfo.listener, cinfo.sock)) {
                m_pin.writeUnlock();
                return;
            }
            *HttpConnectionSlot dispatch_slot = connections{dispatch_uh}.conn_slot ?? cinfo.conn_slot;
            remove connections{dispatch_uh};
            # the dispatch is counted by its listener, whose stop waits for it (qore#7692); read from the
            # parameter, not from the locals that the request's closure captures, whose access costs more.  A
            # deleted Counter is no value for its class type (qore#7760): getDispatchCounter() raises an exception, as
            # does its inc() if another thread deleted it meanwhile; the request cannot be counted then, and the
            # catch below refuses it (qore#8005)
            dispatch_counter = (cinfo.listener ? cinfo.listener.getDispatchCounter() : NOTHING) ?? dispatch_count;
            dispatch_counter.inc();
            if (dispatch_slot) {
                dispatch_slot_id = ++in_flight_seq;
                in_flight_slots{dispatch_uh} = {"slot": dispatch_slot, "id": dispatch_slot_id};
            }
            m_pin.writeUnlock();
            # until it is handed to the handler pool, the dispatch runs in this thread (the callback dispatcher
            # worker), where an inline handler, or a preparation of the request, that stops or releases the server
            # waits for a drain, which ends this dispatch (see waitDrain())
            Priv::running_dispatch = dispatch_counter;
            # the dispatch is ended (see endDispatch()) on each of its exits below: after the result was handled, last
            # on an error, after the connection was closed (see endFailedDispatchOf() and endUnsubmittedDispatchOf()),
            # or by the handler-pool task (an on_exit block here costs every request, qore#5899).  The target's code
            # that runs here (tryInlineRequest(), prepareHttpRequest()) can delete the controller: the dispatch then
            # ends with the static methods, as no method of a deleted controller can be called (qore#8005)

            # Try lightweight inline path first (no body, handler opts in via canHandleInline).
            # This runs directly on the call_dispatcher worker — no handler_pool thread hop.
            # The inline path skips context setup, auth, and logging for maximum throughput.
            *hash<HttpRequestResultInfo> inline_result = dispatch_target.tryInlineRequest(conn_info);
            if (inline_result) {
                # the header fields are not read again for a request without a body, as most of them are
                if (exists length_field || dispatch_sock.pendingHttpChunkedBody()) {
                    inline_result = HttpAsyncSocketIoController::getEarlyResult(conn_info, remove inline_result);
                }
                handleRequestResult(dispatch_sock, dispatch_uh, dispatch_cinfo, dispatch_cx,
                    remove inline_result, dispatch_target);
                handled1 = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            # an exception raised before the dispatch was counted, which is refused: by m_pin.writeLock() itself (the
            # lock is not held, and dispatch_counter has no value), or while the lock that counts the dispatch was
            # held (the assignment of a deleted Counter, or its inc() if another thread deleted it meanwhile;
            # qore#8005), which is released then.  No target code has run then.  The lock is read through the pin,
            # which is valid also when the controller was deleted: by the target's code once the dispatch is counted,
            # or by another thread while this one waited for the lock, which it then takes after the members were
            # freed (qore#8166)
            if (!exists dispatch_counter || m_pin.writeLockOwner()) {
                if (m_pin.writeLockOwner()) {
                    m_pin.writeUnlock();
                }
                # a deleted controller (see refuseUncountedDispatchOf()) leaves the original error to the caller
                if (HttpAsyncSocketIoController::refuseUncountedDispatchOf(self, dispatch_uh, cinfo,
                        dispatch_state != HttpConnectionState::Http3
                        && dispatch_state != HttpConnectionState::Http3Sending)) {
                    rethrow;
                }
                return;
            }
            # the connection is closed, then the dispatch ends, unless a drain in this thread ended it
            HttpAsyncSocketIoController::endFailedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                dispatch_target, dispatch_listener, dispatch_cx, ex, "handling inline request", "inline request",
                dispatch_state != HttpConnectionState::Http3 && dispatch_state != HttpConnectionState::Http3Sending);
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            return;
        }
        # the result was handled: the dispatch ends after it (outside the try, so that it ends once)
        if (handled1) {
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            # the dispatch ends here, unless a drain in this thread ended it
            if (Priv::running_dispatch) {
                Priv::running_dispatch = NOTHING;
                # the target's code (or the release of the result's request_hold) can have deleted the controller,
                # whose members cannot be read then, or the Counter, which has no count to end (qore#8005): a deleted
                # object is False, which is checked instead of a try, which would cost every request.  As in the rest
                # of this method, a deletion by another thread while it runs is not handled
                if (!self) {
                    HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, dispatch_sock, False);
                } else if (dispatch_counter) {
                    if (draining) {
                        endDispatch(dispatch_uh, dispatch_counter);
                    } else {
                        dispatch_counter.dec();
                    }
                }
            }
            return;
        }

        # the place of the request while it waits for a thread, if their number has a limit
        *Priv::HttpWaitingRequest waiting;
        # Give the target a protocol-independent admission point before the shared handler queue.
        bool handled2;
        try {
            *hash<HttpRequestResultInfo> prepared_result;
            if (waiting_requests && !(waiting = waiting_requests.take())) {
                prepared_result = refuseWaitingRequest(conn_info, dispatch_ttl);
            } else {
                prepared_result = dispatch_target.prepareHttpRequest(conn_info);
            }
            if (prepared_result) {
                handleRequestResult(dispatch_sock, dispatch_uh, dispatch_cinfo, dispatch_cx,
                    HttpAsyncSocketIoController::getEarlyResult(conn_info, remove prepared_result),
                    dispatch_target);
                handled2 = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the connection is closed, then the dispatch ends, unless a drain in this thread ended it
            HttpAsyncSocketIoController::endFailedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                dispatch_target, dispatch_listener, dispatch_cx, ex, "preparing request", "request preparation",
                dispatch_state != HttpConnectionState::Http3 && dispatch_state != HttpConnectionState::Http3Sending);
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            return;
        }
        # the result was handled: the dispatch ends after it (outside the try, so that it ends once)
        if (handled2) {
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            # the dispatch ends here, unless a drain in this thread ended it
            if (Priv::running_dispatch) {
                Priv::running_dispatch = NOTHING;
                # the target's code (or the release of the result's request_hold) can have deleted the controller,
                # whose members cannot be read then, or the Counter, which has no count to end (qore#8005): a deleted
                # object is False, which is checked instead of a try, which would cost every request.  As in the rest
                # of this method, a deletion by another thread while it runs is not handled
                if (!self) {
                    HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, dispatch_sock, False);
                } else if (dispatch_counter) {
                    if (draining) {
                        endDispatch(dispatch_uh, dispatch_counter);
                    } else {
                        dispatch_counter.dec();
                    }
                }
            }
            return;
        }

        # The inline and preparation callbacks returned NOTHING — dispatch to the handler_pool.
        # onHttpRequest / processNativeRequest may read the request body or
        # block while waiting for controller-backed socket I/O, so it must run
        # on a handler thread, not the call_dispatcher worker.
        code<nothing()> request_handler = sub () {
            # the task cannot run the request (its target's saveDispatchContext() raised an exception, or the task
            # never took its work item): the dispatch ends without it (see runDispatchBody(), qore#7769, and
            # Priv::HttpHandlerHandoff::abortDispatch(), qore#7784)
            if (Priv::aborting_dispatch) {
                # static, so that the dispatch ends also when the controller was deleted (qore#7784)
                HttpAsyncSocketIoController::endAbortedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                    dispatch_target, conn_info,
                    dispatch_state != HttpConnectionState::Http3
                        && dispatch_state != HttpConnectionState::Http3Sending);
                HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
                return;
            }
            # the dispatch that this thread runs, which a drain that this thread waits for ends (see waitDrain())
            Priv::running_dispatch = dispatch_counter;
            try {
                hash<HttpRequestResultInfo> result = dispatch_target.onHttpRequest(conn_info);
                if (result.persistent_request_end) {
                    persistentRequestReturned(dispatch_target, conn_info, result.persistent_request_end);
                }
                handleRequestResult(dispatch_sock, dispatch_uh, dispatch_cinfo, dispatch_cx, remove result,
                    dispatch_target);
            } catch (hash<ExceptionInfo> ex) {
                # the connection is closed, then the dispatch ends, unless a drain in this thread ended it; static, so
                # that the dispatch ends also when the controller was deleted (qore#7784)
                HttpAsyncSocketIoController::endFailedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                    dispatch_target, dispatch_listener, dispatch_cx, ex, "handling keep-alive request",
                    "keep-alive request",
                    dispatch_state != HttpConnectionState::Http3
                        && dispatch_state != HttpConnectionState::Http3Sending);
                HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
                return;
            }
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            # test hook (a debug build of the library only): the result was handled, the dispatch has not ended
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_dispatch_result_hook) {
                HttpAsyncSocketIoController::callDispatchResultHook(self, dispatch_uh);
            }
            # the dispatch ends here, unless a drain in this thread ended it
            if (Priv::running_dispatch) {
                Priv::running_dispatch = NOTHING;
                try {
                    if (draining) {
                        endDispatch(dispatch_uh, dispatch_counter);
                    } else {
                        dispatch_counter.dec();
                    }
                } catch () {
                    # the controller was deleted after the result was handled (a task of a pool that outlived it):
                    # the dispatch still ends; endDispatch() ends the count last, so it has not ended (qore#7784)
                    HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, dispatch_sock, False);
                }
            }
        };

        # the handler-pool task runs the dispatch in its own thread, which a drain there ends (see waitDrain())
        Priv::running_dispatch = NOTHING;
        # the task ends the dispatch once it is submitted; the closure is handed over, so that the worker releases it
        # (qore#7792)
        try {
            submitDispatchToHandlerPool(dispatch_target, remove request_handler, waiting);
        } catch (hash<ExceptionInfo> ex) {
            # the connection is closed, then the dispatch ends; static, as the target's code can have deleted the
            # controller, whose submission then fails (qore#8005)
            HttpAsyncSocketIoController::endUnsubmittedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                dispatch_target, conn_info, ex, "Failed to submit handler",
                dispatch_state != HttpConnectionState::Http3 && dispatch_state != HttpConnectionState::Http3Sending);
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
        }
    }

    #! Ends an HTTP/1.1 dispatch whose task cannot run its body: the request is not handled, and its connection is
    #! closed (qore#7769)
    /** As when the task cannot be submitted (see handleHeaderComplete()): the error is logged, the target's
        preparation of the request is canceled (HttpAsyncTarget::cancelPreparedHttpRequest(): a target that reserves
        resources in prepareHttpRequest() releases them there), and the connection is closed; the target's onError()
        is not called, as the request never reached the target's handling.

        The dispatch ends last, after the connection was closed, so that a stop of the request's listener, which waits
        for it, returns only then; the steps do not depend on each other: each one is taken when another raises an
        exception.  A socket, target or Counter that was deleted is no value for its class type (qore#7996), and is
        not used

        @param canceled set to @ref True once the target's preparation of the request was canceled: if the controller
        was deleted meanwhile, the end of the dispatch cannot be called here, and the caller, which ends it, does not
        cancel the preparation again
    */
    private endAbortedDispatch(string uh, *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target,
            hash<HttpConnectionInfo> conn_info, bool close_sock, reference<bool> canceled) {
        *hash<ExceptionInfo> ex = Priv::aborting_dispatch;
        # the dispatch that this thread runs, which a drain that the cancel waits for ends (see waitDrain())
        Priv::running_dispatch = dispatch_counter;
        on_exit endRunningDispatch(uh, dispatch_counter);
        # a target that was deleted (no value) has no preparation to cancel: its request is refused (qore#8091).
        # close_sock is always True here: an HTTP/1.1 dispatch is made only from the states of a TCP connection
        # (handleHeaderComplete(), handleBodyComplete()), never from those of an HTTP/3 listener, whose requests are
        # dispatched, and refused, by handleHttp3Request() (qore#8016, qore#8116)
        if (!target && close_sock && sock) {
            canceled = True;
            refuseHttp1RequestOfDeletedTarget(uh, sock, conn_info.listener, conn_info.cx);
            return;
        }
        logRequest(conn_info, LoggerLevel::ERROR,
            "Request of %y not handled: %s", uh, log_get_masked_exception_summary(ex));
        cancelPreparedRequest(uh, target, conn_info);
        # the cancel has run, also if the controller was deleted in it (qore#7996)
        canceled = True;
        if (close_sock && sock) {
            try { sock.close(); } catch () {}
        }
    }

    #! Ends an HTTP/1.1 dispatch whose task cannot run the request, also when the controller was deleted (qore#7784)
    /** Called by the dispatch's closure: endAbortedDispatch(), and if the controller was deleted (a task of a handler
        pool that outlived it), endOrphanedDispatch(); static, as no method of a deleted controller can be called.
        A deleted object is no value for a class type (qore#7760): a deleted socket or target (which the target's own
        code can delete) is not used, and a deleted Counter leaves no count to end (qore#7996).  Raises no exception
    */
    private:internal static endAbortedDispatchOf(*HttpAsyncSocketIoController ctrl, string uh,
            *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target, hash<HttpConnectionInfo> conn_info,
            bool close_sock) {
        # the dispatch is the one that this thread runs until it ends, also if the controller is gone (no value if
        # its Counter was deleted, which endOrphanedDispatch() below then does not end)
        Priv::running_dispatch = dispatch_counter;
        # set when the target's preparation of the request has been canceled, which is not done twice (qore#7996)
        bool canceled;
        # a deleted controller is no value for its class type: ctrl is then no value, and the dispatch ends below
        if (ctrl) {
            try {
                ctrl.endAbortedDispatch(uh, dispatch_counter, sock, target, conn_info, close_sock, \canceled);
            } catch () {
            }
        }
        if (Priv::running_dispatch === dispatch_counter) {
            HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, sock, close_sock,
                canceled ? NOTHING : target, conn_info);
        }
    }

    #! Ends an HTTP/1.1 dispatch whose request failed in its handler-pool task or in the thread of the controller's
    #! callbacks, also when the controller was deleted (qore#7784, qore#8005)
    /** Called by the dispatch's closure, and in the thread of the controller's callbacks when the target's
        tryInlineRequest() or prepareHttpRequest() fails (whose code can delete the controller, qore#8005):
        endFailedDispatch(), and if the controller was deleted while the request ran (a task of a handler pool that
        outlived it, or the target's code), endOrphanedDispatch(), unless a drain in this thread ended the
        dispatch; static, as no method of a deleted controller can be called.  A deleted object is no value for a
        class type (qore#7760): a deleted socket or target (which the request's handler can delete) is not used, and a
        deleted Counter leaves no count to end (qore#7996).  Raises no exception
    */
    private:internal static endFailedDispatchOf(*HttpAsyncSocketIoController ctrl, string uh,
            *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target,
            *HttpServer::HttpListenerInterface listener, hash<auto> cx, hash<ExceptionInfo> ex, string what,
            string phase, bool close_sock) {
        # a deleted Counter (no value) leaves no count to end; the dispatch is no value as the one that this thread
        # runs, so that the connection is still closed below if the controller is gone (qore#7996)
        if (!dispatch_counter) {
            Priv::running_dispatch = NOTHING;
        }
        # a deleted controller is no value for its class type: ctrl is then no value, and the dispatch ends below
        if (ctrl) {
            try {
                ctrl.endFailedDispatch(uh, dispatch_counter, sock, target, listener, cx, ex, what, phase, close_sock);
            } catch () {
            }
        }
        if (Priv::running_dispatch === dispatch_counter) {
            HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, sock, close_sock);
        }
    }

    #! Calls the test hook of the result of a dispatch (see dbgSetDispatchResultHook()); static, as the hook can delete
    #! the controller; an exception that it raises is ignored
    private:internal static callDispatchResultHook(*HttpAsyncSocketIoController ctrl, string uh) {
        *code<nothing(HttpAsyncSocketIoController, string)> hook = dbg_dispatch_result_hook;
        # a deleted controller is no value for its class type: the hook is not called then
        if (hook && ctrl) {
            try {
                hook(ctrl, uh);
            } catch () {
            }
        }
    }

    #! Calls the test hook of the end of a dispatch on an error path (see dbgSetRunningDispatchEndHook()); static, as
    #! the hook can have the controller deleted; an exception that it raises is ignored
    private:internal static callRunningDispatchEndHook(*HttpAsyncSocketIoController ctrl, string uh) {
        *code<nothing(HttpAsyncSocketIoController, string)> hook = dbg_running_dispatch_end_hook;
        # a deleted controller is no value for its class type: the hook is not called then
        if (hook && ctrl) {
            try {
                hook(ctrl, uh);
            } catch () {
            }
        }
    }

    #! Calls the test hook of the submission of a connection operation (see dbgSetConnectionSubmitHook()); an
    #! exception that it raises is ignored
    private:internal static callConnectionSubmitHook(HttpAsyncSocketIoController ctrl, string uh) {
        *code<nothing(HttpAsyncSocketIoController, string)> hook = dbg_connection_submit_hook;
        if (hook) {
            try {
                hook(ctrl, uh);
            } catch () {
            }
        }
    }

    #! Calls the test hook between drainPendingServerResumes() and notifier re-arm (see dbgSetServerResumeDrainHook());
    #! an exception that it raises is ignored
    private:internal static callServerResumeDrainHook(*HttpAsyncSocketIoController ctrl) {
        *code<nothing(HttpAsyncSocketIoController)> hook = dbg_server_resume_drain_hook;
        if (hook && ctrl) {
            try {
                hook(ctrl);
            } catch () {
            }
        }
    }

    #! Ends an HTTP/1.1 dispatch of a controller that was deleted (qore#7784)
    /** A task of a handler pool that outlived its controller (the controller was stopped in a task of its own pool,
        and the thread that stops the pool could not be started) runs, or is canceled, after the controller was
        deleted: the methods that end its dispatch cannot be called.  The connection is closed, then the dispatch
        ends; static and with no lock, it raises no exception.  A deleted object is no value for a class type
        (qore#7760): a socket, target or Counter that was deleted is not used (qore#7996)

        @param dispatch_counter the Counter that counts the dispatch; no value if it was deleted
        @param sock the connection's socket; no value if it was deleted
        @param close_sock @ref True to close the socket (not the shared UDP socket of an HTTP/3 listener)
        @param target the target of a request whose handler did not run, whose preparation of the request is canceled;
        no value if it was deleted
        @param conn_info the request, with \a target
    */
    private:internal static endOrphanedDispatch(*Counter dispatch_counter, *Socket sock, bool close_sock,
            *HttpAsyncTarget target, *hash<HttpConnectionInfo> conn_info) {
        Priv::running_dispatch = NOTHING;
        if (conn_info) {
            # a deleted target has no preparation to cancel (see Priv::HttpTaskHandoff::callTarget()); any other
            # error is ignored, as there is no controller to log it
            try {
                Priv::HttpTaskHandoff::callTarget(target, sub () { target.cancelPreparedHttpRequest(conn_info); });
            } catch () {
            }
        }
        if (close_sock && sock) {
            try { sock.close(); } catch () {}
        }
        # a deleted Counter leaves no count to end
        if (dispatch_counter) {
            try {
                dispatch_counter.dec();
            } catch (hash<ExceptionInfo> ex) {
                # not expected: the dispatch is counted until here
                @assert(False, sprintf("%s: %s", ex.err, ex.desc));
            }
        }
    }

    #! Ends an HTTP/1.1 dispatch whose task could not be submitted to the handler pool: the error is logged, the
    #! target's preparation of the request is canceled and the connection is closed, then the dispatch ends
    /** As endAbortedDispatch(), in the thread that submitted the task, which runs the dispatch again; a socket,
        target or Counter that was deleted (qore#7996) is no value, and is not used

        @param canceled set to @ref True once the target's preparation of the request was canceled: if the controller
        was deleted meanwhile, the end of the dispatch cannot be called here, and the caller
        (endUnsubmittedDispatchOf()), which ends it, does not cancel the preparation again
    */
    private endUnsubmittedDispatch(string uh, *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target,
            hash<HttpConnectionInfo> conn_info, hash<ExceptionInfo> ex, string msg, bool close_sock,
            reference<bool> canceled) {
        # the dispatch that this thread runs, which a drain that the cancel waits for ends (see waitDrain())
        Priv::running_dispatch = dispatch_counter;
        on_exit endRunningDispatch(uh, dispatch_counter);
        # a target that was deleted (no value) cannot take the task, and has no preparation to cancel: its request is
        # refused (qore#8091)
        if (!target && close_sock && sock) {
            canceled = True;
            refuseHttp1RequestOfDeletedTarget(uh, sock, conn_info.listener, conn_info.cx);
            return;
        }
        logRequest(conn_info, LoggerLevel::ERROR,
            "%s for %y: %s", msg, uh, log_get_masked_exception_summary(ex));
        cancelPreparedRequest(uh, target, conn_info);
        # the cancel has run, also if the controller was deleted in it
        canceled = True;
        if (close_sock && sock) {
            try { sock.close(); } catch () {}
        }
    }

    #! Ends an HTTP/1.1 dispatch whose task could not be submitted to the handler pool, also when the controller was
    #! deleted (qore#8005)
    /** Called in the thread of the controller's callbacks, whose target's code (tryInlineRequest(),
        prepareHttpRequest()) can delete the controller, and the submission of the task then fails:
        endUnsubmittedDispatch(), and if the controller was deleted, endOrphanedDispatch(), which cancels the target's
        preparation of the request unless it was canceled already; static, as no method of a deleted controller can
        be called.  Raises no exception
    */
    private:internal static endUnsubmittedDispatchOf(*HttpAsyncSocketIoController ctrl, string uh,
            *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target, hash<HttpConnectionInfo> conn_info,
            hash<ExceptionInfo> ex, string msg, bool close_sock) {
        # the dispatch is the one that this thread runs until it ends, also if the controller is gone
        Priv::running_dispatch = dispatch_counter;
        # set when the target's preparation of the request has been canceled, which is not done twice
        bool canceled;
        # a deleted controller is no value for its class type: ctrl is then no value, and the dispatch ends below
        if (ctrl) {
            try {
                ctrl.endUnsubmittedDispatch(uh, dispatch_counter, sock, target, conn_info, ex, msg, close_sock,
                    \canceled);
            } catch () {
            }
        }
        if (Priv::running_dispatch === dispatch_counter) {
            HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, sock, close_sock,
                canceled ? NOTHING : target, conn_info);
        }
    }

    #! Returns @ref True if the exception was raised while the result of an HTTP/1.1 request was handled
    /** The response can have been sent then (see handleRequestResult()); a method of its own, so that its code is out
        of the path of every request (qore#8091)
    */
    private:internal static bool raisedInResultHandling(hash<ExceptionInfo> ex) {
        foreach auto frame in (ex.callstack) {
            if (frame.function =~ /handleRequestResult$/) {
                return True;
            }
        }
        return False;
    }

    #! Refuses an HTTP/1.1 request whose async target was deleted before its response (qore#8091)
    /** A deleted object is no value for its class type (qore#7760): a target that was deleted after the request was
        dispatched (by another thread, or by its own code), in its preparation, before or after its task took it, or
        before its result was handled, cannot answer the request.  As for an HTTP/3 request (see
        Priv::DeletedTargetRefusal, qore#8016), the request is answered with 503 (Service Unavailable), which is
        logged, and the connection is closed after the response; it is closed at once if the response cannot be
        started, or if the request's listener was removed or its connections closed (qore#7692).  The response is sent
        by the controller as a connection operation of the listener, which the stop of the listener closes; the
        dispatch ends when the response has been submitted, as for a request refused for its deleted dispatch Counter
        (see refuseUncountedDispatch()).  The listener's accepts are stopped by its next accept, which takes the
        deleted target (qore#8011).  A method of its own, so that its code is out of the path of every request; raises
        no exception

        @param uh the connection's unique hash
        @param sock the connection's socket
        @param listener the request's listener
        @param cx the connection's context
    */
    private:internal refuseHttp1RequestOfDeletedTarget(string uh, Socket sock,
            *HttpServer::HttpListenerInterface listener, hash<auto> cx) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logRequest(cx."log-context", LoggerLevel::ERROR,
            "the async target of %y was deleted: the request is refused", uh);
        bool sent;
        try {
            # a request of a listener whose connections were closed is not answered (qore#7692)
            if (have_removed_listeners) {
                AutoReadLock al(m_pin);
                if (listenerClosedUnlocked(listener)) {
                    try { sock.close(); } catch () {}
                    return;
                }
            }
            # the connection's entry takes a target that refuses its requests in the place of the deleted one, as the
            # entry's target cannot be no value
            sent = sendBadRequest(uh, <HttpActiveConnectionInfo>{
                "sock": sock,
                "listener": listener,
                "cx": cx,
                "target": new Priv::DeletedTargetRefusal(self),
                "ssl": sock.isSecure(),
            }, "Service Unavailable", 503, "Service Unavailable");
        } catch () {
            # the response could not be started or submitted: the connection is closed below
        }
        if (!sent) {
            try { sock.close(); } catch () {}
        }
    }

    #! Cancels the target's preparation of an HTTP/1.1 request that is not handled; an error is logged
    /** A target that was deleted (qore#7996), also during the call (qore#8600), has no preparation to cancel
    */
    private cancelPreparedRequest(string uh, *HttpAsyncTarget target, hash<HttpConnectionInfo> conn_info) {
        try {
            # a target deleted before or during the call has no preparation to cancel, and no error is logged (see
            # Priv::HttpTaskHandoff::callTarget())
            Priv::HttpTaskHandoff::callTarget(target, sub () { target.cancelPreparedHttpRequest(conn_info); });
        } catch (hash<ExceptionInfo> cancel_ex) {
            logRequest(conn_info, LoggerLevel::ERROR,
                "Failed to cancel request preparation for %y: %s", uh,
                log_get_masked_exception_summary(cancel_ex));
        }
    }

    #! Ends an HTTP/1.1 dispatch whose request failed in this thread: the error is logged, the target's onError() is
    #! called and the connection is closed, then the dispatch ends
    /** The dispatch ends last, so that a stop of the request's listener, which waits for it, returns only when the
        connection was closed; the steps do not depend on each other.  While they run, the dispatch is the one that
        this thread runs (\c Priv::running_dispatch), so that a drain that onError() waits for ends it (see
        waitDrain()).  A socket, target or Counter that was deleted (the request's handler can delete them, qore#7996)
        is no value for its class type: onError() is then not called for a deleted socket or target, a deleted socket
        is not closed, and a deleted Counter leaves no count to end
    */
    private endFailedDispatch(string uh, *Counter dispatch_counter, *Socket sock, *HttpAsyncTarget target,
            *HttpServer::HttpListenerInterface listener, hash<auto> cx, hash<ExceptionInfo> ex, string what,
            string phase, bool close_sock) {
        on_exit endRunningDispatch(uh, dispatch_counter);
        # a target that was deleted (no value) before the request's result was handled cannot answer it: the request
        # is refused (qore#8091); an error raised while the result was handled (whose response can have been sent
        # already, as an InputStream response is sent in this thread) closes the connection, as before
        if (!target && close_sock && sock && !HttpAsyncSocketIoController::raisedInResultHandling(ex)) {
            refuseHttp1RequestOfDeletedTarget(uh, sock, listener, cx);
            return;
        }
        logRequest(cx."log-context", LoggerLevel::ERROR,
            "Error %s for %y: %s", what, uh, log_get_masked_exception_summary(ex));
        try {
            dispatchOnError(target, sock, ex, listener, cx, uh, phase);
        } catch () {
        }
        if (close_sock && sock) {
            try { sock.close(); } catch () {}
        }
    }

    #! Ends the HTTP/1.1 dispatch that this thread runs, unless a drain in this thread ended it
    /** A Counter that was deleted (qore#7996) is no value: it leaves no count to end
    */
    private endRunningDispatch(string uh, *Counter dispatch_counter) {
        if (!Priv::running_dispatch || !dispatch_counter) {
            Priv::running_dispatch = NOTHING;
            return;
        }
        # test hook (a debug build of the library only, qore#7784)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_running_dispatch_end_hook) {
            HttpAsyncSocketIoController::callRunningDispatchEndHook(self, uh);
        }
        # the dispatch stays the one that this thread runs until its count has ended: if the controller is deleted
        # meanwhile (a task of a pool that outlived it, qore#7784), a member access below raises an exception, and
        # the static caller (endFailedDispatchOf(), endAbortedDispatchOf()) ends the count, which it does only while
        # the dispatch is the one that this thread runs
        bool drain;
        try {
            drain = draining;
        } catch () {
            # the controller was deleted: the dispatch does not drain any more
        }
        # a Counter that the hook or a log appender deleted (a deleted object is no value) has no count to end
        if (drain && dispatch_counter) {
            try {
                # ends the count last
                endDispatch(uh, dispatch_counter);
                Priv::running_dispatch = NOTHING;
                return;
            } catch (hash<ExceptionInfo> ex) {
                # the count has not ended: it ends below
                logIntern(LoggerLevel::ERROR, "Error ending the dispatch of %y while draining: %s", uh,
                    log_get_masked_exception_summary(ex));
            }
        }
        # the log above runs the logger's appenders, and a drain that one of them starts in this thread ends the count
        # of the dispatch that this thread runs and clears it (endOwnDispatch()): the count ends here only if it has
        # not ended yet
        if (Priv::running_dispatch === dispatch_counter) {
            Priv::running_dispatch = NOTHING;
            if (dispatch_counter) {
                dispatch_counter.dec();
            }
        }
    }

    #! Answers a request whose body did not arrive in time (see RequestBodyBound) with 408 (Request Timeout)
    /** @return True if the response is sent, after which the connection is closed
    */
    private bool refuseSlowBody(string uh, hash<HttpActiveConnectionInfo> cinfo, hash<ExceptionInfo> ex) {
        logRequest(cinfo, LoggerLevel::ERROR, "HTTP/1.1 request body read timeout on %s: %s", uh,
            log_get_masked_exception_summary(ex));
        return sendBadRequest(uh, cinfo, "Request Timeout: the request body did not arrive in time (listener options "
            "\"request_body_min_rate\", \"request_body_min_rate_window\" and \"request_body_timeout\")", 408,
            "Request Timeout");
    }

    #! Takes a part of a request body and reads the next one, or dispatches the request when the body is complete
    private readNextBodyPart(string uh, hash<HttpActiveConnectionInfo> cinfo, *binary data) {
        *HttpServer::PendingRequestBody pending = cinfo.pending_body;
        bool first = False;
        # no data: the client closed the connection before the end of the body
        if (!data) {
            try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
            # on a clean half-close (plain FIN or TLS close_notify), the socket stayed open: answer with 400 Bad
            # Request (non-blocking, with ordinary response timeout; a failed write on full-close produces no error
            # in the log; qore#10277)
            if (cinfo.sock.isOpen()) {
                int have = pending ? pending.getReceived() : 0;
                if (sendBadRequest(uh, cinfo,
                        sprintf("Incomplete request body: client closed connection after %d of %d bytes",
                            have, cinfo.pending_body_size), 400, "Bad Request", True)) {
                    return;
                }
            }
            handleConnectionClosed(uh, cinfo);
            return;
        }
        if (!pending) {
            pending = new HttpServer::PendingRequestBody(cinfo.pending_body_size, cinfo.listener,
                cinfo.pending_body_start);
            first = True;
        }
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AbstractPollOperation body_op;
        try {
            int rest = pending.add(data);
            # a body that is complete, or for which there is no room beside the others: a handler thread reads the rest
            # of it then, after the login was checked
            if (!rest || (first && !pending.reserve(pending_bodies))) {
                try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
                handleBodyComplete(uh, cinfo, rest ? NOTHING : pending.take(), pending);
                return;
            }
            body_op = cinfo.sock.startPollRecvAvailableBinary(rest);
        } catch (hash<ExceptionInfo> ex) {
            try { cinfo.sock.setKeepOpenOnPeerEof(False); } catch () {}
            if (ex.err == "HTTP-REQUEST-BODY-TIMEOUT" && refuseSlowBody(uh, cinfo, ex)) {
                return;
            }
            logRequest(cinfo, LoggerLevel::ERROR, "Error reading the body for %y: %s", uh,
                log_get_masked_exception_summary(ex));
            handleConnectionClosed(uh, cinfo);
            return;
        }
        hash<HttpActiveConnectionInfo> new_cinfo;
        {
            AutoWriteLock al(m_pin);
            # a connection that a stop of the controller or the close of its listener's connections took is gone
            if (!connections{uh} || (have_removed_listeners && connectionRefusedUnlocked(uh, cinfo.sock))) {
                return;
            }
            hash<HttpActiveConnectionInfo> upd = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
            upd.stream_op = body_op;
            upd.pending_body = pending;
            new_cinfo = putConnUnlocked(uh, upd);
        }
        submitConnectionOp(uh, new_cinfo);
    }

    #! Handles completion of H1 async body reading
    /** Dispatches the request to the handler with the pre-read body stored in
        \c cx."header-info".body (same convention as H2/H3 paths).

        @param uh unique hash of the socket
        @param cinfo the connection info (must have pending_hdr/pending_header_info set)
        @param body_data the body data read by the I/O controller (may be NOTHING for empty body)
        @param pending the body, if it was not complete with its first part: it holds the room of the body until a
        thread has the request, and the part that has arrived if \a body_data has no value, for which the thread reads
        the rest
    */
    private handleBodyComplete(string uh, hash<HttpActiveConnectionInfo> cinfo, *binary body_data,
            *HttpServer::PendingRequestBody pending) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # a draining server answers the request and closes the connection (see handleHeaderComplete())
        if (draining && drainsConn(cinfo.listener)) {
            cinfo.pending_header_info.close = True;
        }
        string dispatch_uh = uh;
        Socket dispatch_sock = cinfo.sock;
        HttpAsyncTarget dispatch_target = cinfo.target;
        *HttpServer::HttpListenerInterface dispatch_listener = cinfo.listener;
        hash<auto> dispatch_cx = cinfo.cx;
        bool dispatch_ssl = cinfo.ssl;
        string dispatch_state = cinfo.state;
        timeout dispatch_ttl = cinfo.ttl;
        *HttpKeepAlivePollOperation dispatch_keep_alive_op = cinfo.keep_alive_op;
        hash<HttpActiveConnectionInfo> dispatch_cinfo = <HttpActiveConnectionInfo>{
            "sock": dispatch_sock,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "target": dispatch_target,
            "state": dispatch_state,
            "ttl": dispatch_ttl,
            "keep_alive_op": dispatch_keep_alive_op,
            "ssl": dispatch_ssl,
        };

        # Build the connection info from saved headers (same as handleHeaderComplete)
        hash<HttpConnectionInfo> conn_info = <HttpConnectionInfo>{
            "sock": dispatch_sock,
            "hdr": cinfo.pending_hdr,
            "header_info": cinfo.pending_header_info,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "keep_alive": True,
            "ssl": dispatch_ssl,
        };

        # Store the pre-read body for the handler (same convention as H2/H3)
        if (body_data) {
            conn_info.header_info.body = body_data;
        }
        if (pending) {
            pending.dispatch();
            conn_info.header_info.pending_body = pending;
        }

        logRequest(cinfo, LoggerLevel::DEBUG, "Body read complete for %y: %d bytes", uh,
            body_data ? body_data.size() : 0);

        if (routeRequestToPersistentQueue(dispatch_uh, conn_info)) {
            return;
        }

        # Remove from our tracking — handler thread owns the socket now; the dispatch is counted until it ends (see
        # endDispatch())
        # the Counter that counts this dispatch, which the controller replaces when it is restarted (see start())
        Counter dispatch_counter;
        int dispatch_slot_id = 0;
        # the dispatch is counted in the try of the preparation, whose catch refuses a request that cannot be counted,
        # which it tells by the lock that is still held or by dispatch_counter with no value: a try of its own, or a
        # local to tell it, would cost every request (qore#8005)
        bool handled3;
        # the place of the request while it waits for a thread, if their number has a limit
        *Priv::HttpWaitingRequest waiting;
        try {
            # the lock is released below, or by the catch, if an exception is raised while it is held: an
            # AutoWriteLock in a block of the try would cost every request (qore#8005)
            m_pin.writeLock();
            # while draining, the dispatch keeps the drain token of the connection's entry: a drain that started
            # after the entry was read for this dispatch gave the token to the entry, not to the copy that the
            # dispatch was made from
            if (draining) {
                dispatch_cinfo.drain_token = connections{dispatch_uh}.drain_token;
            }
            # a request whose connection's entry is gone (a stop of the controller removed it after it was read for
            # this dispatch, qore#8128), or of a listener whose connections were closed (qore#7692), is not dispatched
            if (have_removed_listeners && dispatchRefusedUnlocked(cinfo.listener, cinfo.sock)) {
                m_pin.writeUnlock();
                return;
            }
            *HttpConnectionSlot dispatch_slot = connections{dispatch_uh}.conn_slot ?? cinfo.conn_slot;
            remove connections{dispatch_uh};
            # the dispatch is counted by its listener, whose stop waits for it (qore#7692); read from the
            # parameter, not from the locals that the request's closure captures, whose access costs more.  A
            # deleted Counter is no value for its class type (qore#7760): getDispatchCounter() raises an exception, as
            # does its inc() if another thread deleted it meanwhile; the request cannot be counted then, and the
            # catch below refuses it (qore#8005)
            dispatch_counter = (cinfo.listener ? cinfo.listener.getDispatchCounter() : NOTHING) ?? dispatch_count;
            dispatch_counter.inc();
            if (dispatch_slot) {
                dispatch_slot_id = ++in_flight_seq;
                in_flight_slots{dispatch_uh} = {"slot": dispatch_slot, "id": dispatch_slot_id};
            }
            m_pin.writeUnlock();
            # until it is handed to the handler pool, the dispatch runs in this thread (the callback dispatcher
            # worker), where an inline handler, or a preparation of the request, that stops or releases the server
            # waits for a drain, which ends this dispatch (see waitDrain())
            Priv::running_dispatch = dispatch_counter;
            # the dispatch is ended (see endDispatch()) on each of its exits below: after the result was handled, last
            # on an error, after the connection was closed (see endFailedDispatchOf() and endUnsubmittedDispatchOf()),
            # or by the handler-pool task (an on_exit block here costs every request, qore#5899).  The target's code
            # that runs here (prepareHttpRequest()) can delete the controller: the dispatch then ends with the static
            # methods, as no method of a deleted controller can be called (qore#8005)

            # Give the target the same pre-dispatch admission point as a bodyless request.
            *hash<HttpRequestResultInfo> prepared_result;
            if (waiting_requests && !(waiting = waiting_requests.take())) {
                prepared_result = refuseWaitingRequest(conn_info, dispatch_ttl);
            } else {
                prepared_result = dispatch_target.prepareHttpRequest(conn_info);
            }
            if (prepared_result) {
                handleRequestResult(dispatch_sock, dispatch_uh, dispatch_cinfo, dispatch_cx,
                    HttpAsyncSocketIoController::getEarlyResult(conn_info, remove prepared_result),
                    dispatch_target);
                handled3 = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            # an exception raised before the dispatch was counted, which is refused: by m_pin.writeLock() itself (the
            # lock is not held, and dispatch_counter has no value), or while the lock that counts the dispatch was
            # held (the assignment of a deleted Counter, or its inc() if another thread deleted it meanwhile;
            # qore#8005), which is released then.  No target code has run then.  The lock is read through the pin,
            # which is valid also when the controller was deleted (see handleHeaderComplete(), qore#8166)
            if (!exists dispatch_counter || m_pin.writeLockOwner()) {
                if (m_pin.writeLockOwner()) {
                    m_pin.writeUnlock();
                }
                # a deleted controller (see refuseUncountedDispatchOf()) leaves the original error to the caller
                if (HttpAsyncSocketIoController::refuseUncountedDispatchOf(self, dispatch_uh, cinfo, True)) {
                    rethrow;
                }
                return;
            }
            # the connection is closed, then the dispatch ends, unless a drain in this thread ended it
            HttpAsyncSocketIoController::endFailedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                dispatch_target, dispatch_listener, dispatch_cx, ex, "preparing request after body read",
                "request preparation after body read", True);
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            return;
        }
        # the result was handled: the dispatch ends after it (outside the try, so that it ends once)
        if (handled3) {
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            # the dispatch ends here, unless a drain in this thread ended it
            if (Priv::running_dispatch) {
                Priv::running_dispatch = NOTHING;
                # the target's code (or the release of the result's request_hold) can have deleted the controller,
                # whose members cannot be read then, or the Counter, which has no count to end (qore#8005): a deleted
                # object is False, which is checked instead of a try, which would cost every request.  As in the rest
                # of this method, a deletion by another thread while it runs is not handled
                if (!self) {
                    HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, dispatch_sock, False);
                } else if (dispatch_counter) {
                    if (draining) {
                        endDispatch(dispatch_uh, dispatch_counter);
                    } else {
                        dispatch_counter.dec();
                    }
                }
            }
            return;
        }

        # Dispatch to handler pool (same as handleHeaderComplete)
        code<nothing()> request_handler = sub () {
            # the task cannot run the request (its target's saveDispatchContext() raised an exception, or the task
            # never took its work item): the dispatch ends without it (see runDispatchBody(), qore#7769, and
            # Priv::HttpHandlerHandoff::abortDispatch(), qore#7784)
            if (Priv::aborting_dispatch) {
                # static, so that the dispatch ends also when the controller was deleted (qore#7784)
                HttpAsyncSocketIoController::endAbortedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                    dispatch_target, conn_info, True);
                HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
                return;
            }
            # the dispatch that this thread runs, which a drain that this thread waits for ends (see waitDrain())
            Priv::running_dispatch = dispatch_counter;
            try {
                hash<HttpRequestResultInfo> result = dispatch_target.onHttpRequest(conn_info);
                if (result.persistent_request_end) {
                    persistentRequestReturned(dispatch_target, conn_info, result.persistent_request_end);
                }
                handleRequestResult(dispatch_sock, dispatch_uh, dispatch_cinfo, dispatch_cx, remove result,
                    dispatch_target);
            } catch (hash<ExceptionInfo> ex) {
                # the connection is closed, then the dispatch ends, unless a drain in this thread ended it; static, so
                # that the dispatch ends also when the controller was deleted (qore#7784)
                HttpAsyncSocketIoController::endFailedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                    dispatch_target, dispatch_listener, dispatch_cx, ex, "handling request after body read",
                    "request after body read", True);
                HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
                return;
            }
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
            # the dispatch ends here, unless a drain in this thread ended it
            if (Priv::running_dispatch) {
                Priv::running_dispatch = NOTHING;
                try {
                    if (draining) {
                        endDispatch(dispatch_uh, dispatch_counter);
                    } else {
                        dispatch_counter.dec();
                    }
                } catch () {
                    # the controller was deleted after the result was handled (a task of a pool that outlived it):
                    # the dispatch still ends; endDispatch() ends the count last, so it has not ended (qore#7784)
                    HttpAsyncSocketIoController::endOrphanedDispatch(dispatch_counter, dispatch_sock, False);
                }
            }
        };

        # the handler-pool task runs the dispatch in its own thread, which a drain there ends (see waitDrain())
        Priv::running_dispatch = NOTHING;
        # the task ends the dispatch once it is submitted; the closure is handed over, so that the worker releases it
        # (qore#7792)
        try {
            submitDispatchToHandlerPool(dispatch_target, remove request_handler, waiting);
        } catch (hash<ExceptionInfo> ex) {
            # the connection is closed, then the dispatch ends; static, as the target's code can have deleted the
            # controller, whose submission then fails (qore#8005)
            HttpAsyncSocketIoController::endUnsubmittedDispatchOf(self, dispatch_uh, dispatch_counter, dispatch_sock,
                dispatch_target, conn_info, ex, "Failed to submit handler after body read", True);
            HttpAsyncSocketIoController::clearInFlightSlotOf(self, dispatch_uh, dispatch_slot_id);
        }
    }

    #! Handles the result of request processing
    # @param linfo hash<HttpActiveConnectionInfo> — typed as auto to avoid circular
    #   dependency on HttpActiveConnectionInfo (defined in this module); callers always
    #   pass cinfo which is hash<HttpActiveConnectionInfo>
    # @param uh the key of the connection's entry, the unique hash of its socket, which the caller holds (qore#8144)
    # @param result the result; the callers hand it over (remove), so that its after_send callback is held only by
    #   its holder
    # @param after_send the holder of the result's after_send callback, given only by the deferred handling of the
    #   result, whose after_send callback was removed for it
    private handleRequestResult(Socket sock, string uh, auto linfo, hash<auto> cx,
            hash<HttpRequestResultInfo> result, HttpAsyncTarget target, *Priv::HttpAfterSendHolder after_send) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # the after_send callback is put behind a holder, which is all that the connection's information, the deferred
        # result and the report of the result hold: the handler-pool task that calls the callback takes it, so that it
        # is released there, inside the worker's active count (qore#7989)
        if (result.after_send) {
            after_send = new Priv::HttpAfterSendHolder(remove result.after_send, cx."log-context");
        }
        # the caller gives the key of the connection's entry, the unique hash of its socket, which it holds
        # already: no pseudo-method call per request (qore#8144)
        @assert(uh == get_object_unique_hash(sock));
        # a draining server closes the connection after the response instead of waiting for another request on it, and
        # says so in the response if it sends it (RFC 9112 section 9.6): the response of a request dispatched before
        # the drain started was made for a persistent connection.  Only a result that returns the connection to the
        # idle state is changed: a connection handed to a dedicated handler (WebSocket, SSE) or one that closes after
        # the response is not, as the server closes a long-lived connection with its protocol's close
        # The same holds for a draining listener (qore#7692), and for a request that returns after its listener was
        # removed, or its connections closed: the connection is not kept for another request on the removed listener
        # (qore#5991); and for a request whose result is handled after the controller was stopped (a request that
        # stopped the controller in its handler, or a task of a handler pool that outlived the stop): no stop cancels
        # a connection that the stopped controller keeps (qore#8088).
        if (result.return_to_idle && (draining
                || (have_removed_listeners && linfo.listener && listenerRemoved(linfo.listener))
                || has_been_stopped)) {
            # while only other listeners drain, the connection is kept (see closesAfterResult())
            if (closesAfterResult(linfo)) {
                result.close = True;
                result.return_to_idle = False;
                if (result.code) {
                    result.hdr.Connection = "close";
                }
            }
        }

        timeout response_delay = result.response_delay ?? 0ms;
        remove result.response_delay;
        if (response_delay > 0ms && (responseRequiresHandlerThread(result) || isCloseDelimitedStream(result))) {
            logRequest(cx."log-context", LoggerLevel::WARN, "ignoring response_delay=%y for %y: streaming/blocking "
                "responses cannot be paced on the dispatcher pool", response_delay, uh);
            response_delay = 0ms;
        }
        # a stopped controller keeps no delayed response, which no stop would cancel: the response is sent at once
        # (qore#8088)
        if (response_delay > 0ms && has_been_stopped) {
            response_delay = 0ms;
        } else if (response_delay > 0ms) {
            # the connection holds the after_send callback's holder while the response waits, so that a removal of the
            # connection reports the response as not sent (see endConnectionSseStream(), cancelDelayedResponses())
            *hash<HttpActiveConnectionInfo> entry = writeResponseEntry(uh, <HttpActiveConnectionInfo>{
                "sock": sock,
                "listener": linfo.listener,
                "cx": cx,
                "target": target,
                "state": HttpConnectionState::ResponseDelay,
                "ttl": result.ttl ?? DefaultIdleTimeout,
                "ssl": linfo.ssl,
                "after_send": after_send,
            }, True);
            if (!entry) {
                # stopped since the check above: the response is not sent
                notifyResponseSent(target, after_send, False);
                return;
            }
            # none if the connection refused it
            after_send = entry.after_send;
            bool deferred;
            try {
                # test hook (a debug build of the library only): the target can be deleted here
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_conn_update_hook) {
                    callConnectionUpdateHook("response-delayed", uh);
                }
                deferred = deferRequestResult(uh, response_delay, sub () {
                    # a target that was deleted during the delay is no value for its type: the response is not sent, and
                    # its after_send callback is told so
                    on_error {
                        closeUnsentConnection(uh, sock);
                        if (!target) {
                            endStreamedResponseOfDeletedTarget(uh, sock, linfo, cx, after_send, False);
                        }
                    }
                    handleRequestResult(sock, uh, linfo, cx, result, target, after_send);
                });
            } catch () {
                closeUnsentConnection(uh, sock);
                notifyResponseSent(target, after_send, False);
                rethrow;
            }
            if (deferred) {
                return;
            }
        }

        # NOTE: send_callback responses are NOT converted to InputStream here.
        # send_callback is a streaming producer (may block waiting for data)
        # that must run on the handler thread.  For H1, the handler thread
        # owns the socket exclusively and sendHTTPResponseWithCallback streams
        # correctly.  For H2/H3 multiplexed paths, the conversion happens in
        # handleHttp2MultiplexedResult / handleHttp3MultiplexedResult.

        # An InputStream response body that the I/O thread cannot send: a
        # non-I/O-thread-safe InputStream (its read() runs Qore code), or a
        # body delimited by closing the connection (HTTP/1.0), which the
        # stream poll operations do not support.  Sync-stream it on this
        # handler pool thread, framed as its headers declare.  H1.x is
        # one-connection-per-handler while in-flight, so the async I/O
        # controller doesn't touch this socket until we hand it back via
        # addIdleConnection() (keep-alive) or close it.  read() runs on
        # this handler pool worker — never on the async I/O thread —
        # preserving the architectural rule.
        #
        # This replaces the previous "materialize on handler thread, then
        # submit I/O-thread streaming poll op" pattern, which buffered the
        # whole body in memory.  True streaming with bounded memory.
        bool close_delimited = isCloseDelimitedStream(result);
        if (result.input_stream && (!result.input_stream.isIoThreadSafe() || close_delimited)) {
            sendStreamedResponse(uh, sock, linfo, cx, result, target, after_send, close_delimited);
            return;
        }

        # Opt #3a: InputStream + keep-alive → fused stream send + idle + read header
        # Only use fused I/O-thread path for I/O-thread-safe InputStreams (C++ native);
        # Qore InputStreams (CallbackInputStream etc.) converted to body/send_callback above
        # A response with after_send is never sent with a fused operation: its completion is only observed once
        # the next request header has been read, so it is sent with the operations below, whose completion is
        # observed in handleConnectionResult()
        if (result.code && !result.streaming && result.input_stream && !result.send_callback
                && !result.close && result.return_to_idle && result.hdr."Content-Length"
                && result.input_stream.isIoThreadSafe() && !after_send) {
            try {
                string status_msg = result.status_message ?? "Unknown";
                timeout ttl = result.ttl ?? DefaultIdleTimeout;
                AbstractPollOperation fused_op =
                    sock.startPollSendHttpResponseWithStreamAndReadHeader(
                        result.code, status_msg, "1.1", result.hdr ?? {},
                        result.input_stream, int(result.hdr."Content-Length"), ttl);
                hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                    "sock": sock,
                    "listener": linfo.listener,
                    "cx": cx,
                    "target": target,
                    "state": HttpConnectionState::SendStreamAndReadHeader,
                    "stream_op": fused_op,
                    "ttl": ttl,
                    "ssl": linfo.ssl,
                };
                hash<HttpActiveConnectionInfo> cinfo;
                {
                    AutoWriteLock al(m_pin);
                    cinfo = putConnUnlocked(uh, new_cinfo);
                }
                submitConnectionOp(uh, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cx."log-context", LoggerLevel::ERROR, "Error starting fused stream send+read for %y: %s",
                    uh, log_get_masked_exception_summary(ex));
                closeUnsentConnection(uh, sock);
            }
            return;
        }

        # Opt #3b: InputStream + close or after_send → non-fused stream send (I/O-thread-safe only)
        if (result.code && !result.streaming && result.input_stream && !result.send_callback
                && (result.close || after_send) && result.input_stream.isIoThreadSafe()) {
            try {
                string status_msg = result.status_message ?? "Unknown";
                AbstractPollOperation send_op;
                if (result.hdr."Content-Length") {
                    send_op = sock.startPollSendHttpResponseWithStream(
                        result.code, status_msg, "1.1", result.hdr ?? {},
                        result.input_stream, int(result.hdr."Content-Length"));
                } else {
                    # Chunked stream + close
                    send_op = sock.startPollSendHttpChunkedResponseWithStream(
                        result.code, status_msg, "1.1", result.hdr ?? {},
                        result.input_stream);
                }
                hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                    "sock": sock,
                    "listener": linfo.listener,
                    "cx": cx,
                    "target": target,
                    "state": HttpConnectionState::SendStreamResponse,
                    "stream_op": send_op,
                    "ssl": linfo.ssl,
                    "after_send": after_send,
                    "return_to_idle_after_send": exists after_send && !result.close && result.return_to_idle,
                    "ttl": result.ttl ?? DefaultIdleTimeout,
                };
                hash<HttpActiveConnectionInfo> cinfo = writeResponseEntry(uh, new_cinfo);
                submitConnectionOp(uh, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cx."log-context", LoggerLevel::ERROR, "Error starting stream send for %y: %s",
                    uh, log_get_masked_exception_summary(ex));
                closeUnsentConnection(uh, sock);
                notifyResponseSent(target, after_send, False);
            }
            return;
        }

        # Opt #3: Use fused send+idle+read operation when possible
        # This bypasses the blocking sendHTTPResponse() on the handler thread and
        # combines send + idle wait + header read into a single non-blocking operation
        # on the I/O thread.
        # Requirements: has response, not streaming, not using InputStream or send_callback,
        # returning to idle
        if (result.code && !result.streaming && !result.input_stream && !result.send_callback
                && !result.close && result.return_to_idle && !after_send) {
            try {
                string status_msg = result.status_message ?? "Unknown";
                timeout ttl = result.ttl ?? DefaultIdleTimeout;
                AbstractPollOperation fused_op = sock.startPollSendHttpResponseAndReadHeader(
                    result.code, status_msg, "1.1", result.hdr ?? {}, result.body, ttl, result.head);
                hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                    "sock": sock,
                    "listener": linfo.listener,
                    "cx": cx,
                    "target": target,
                    "state": HttpConnectionState::SendAndReadHeader,
                    "stream_op": fused_op,
                    "ttl": ttl,
                    "ssl": linfo.ssl,
                };
                hash<HttpActiveConnectionInfo> cinfo;
                {
                    AutoWriteLock al(m_pin);
                    cinfo = putConnUnlocked(uh, new_cinfo);
                }
                submitConnectionOp(uh, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cx."log-context", LoggerLevel::ERROR, "Error starting fused send+read for %y: %s",
                    uh, log_get_masked_exception_summary(ex));
                closeUnsentConnection(uh, sock);
            }
            return;
        }

        # Opt #3d: InputStream + chunked + keep-alive → fused chunked stream send + idle + read header
        # (I/O-thread-safe only; non-I/O-safe InputStreams already converted above)
        if (result.code && !result.streaming && result.input_stream && !result.send_callback
                && !result.close && result.return_to_idle && result.chunked
                && result.input_stream.isIoThreadSafe() && !after_send) {
            try {
                string status_msg = result.status_message ?? "Unknown";
                timeout ttl = result.ttl ?? DefaultIdleTimeout;
                AbstractPollOperation fused_op =
                    sock.startPollSendHttpChunkedResponseAndReadHeader(
                        result.code, status_msg, "1.1", result.hdr ?? {},
                        result.input_stream, ttl);
                hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                    "sock": sock,
                    "listener": linfo.listener,
                    "cx": cx,
                    "target": target,
                    "state": HttpConnectionState::SendStreamAndReadHeader,
                    "stream_op": fused_op,
                    "ttl": ttl,
                    "ssl": linfo.ssl,
                };
                hash<HttpActiveConnectionInfo> cinfo;
                {
                    AutoWriteLock al(m_pin);
                    cinfo = putConnUnlocked(uh, new_cinfo);
                }
                submitConnectionOp(uh, cinfo);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cx."log-context", LoggerLevel::ERROR, "Error starting chunked fused send+read for %y: %s",
                    uh, log_get_masked_exception_summary(ex));
                closeUnsentConnection(uh, sock);
            }
            return;
        }

        # Send HTTP/1.x response if response data is present and not streaming
        if (result.code && !result.streaming) {
            try {
                string status_msg = result.status_message ?? "Unknown";
                if (result.send_callback) {
                    # Stream the send_callback on this handler thread (the
                    # callback is user code that must run here), framed as the
                    # headers declare; with chunked transfer encoding each
                    # return value is one chunk, preserving the record
                    # boundaries that protocols like DataStream rely on, and a
                    # hash return value gives the trailers.  As with the
                    # InputStream branch above, the controller doesn't touch
                    # this socket until it is handed back or closed.
                    HttpServer::http_send_streamed_response(sock, result.code, status_msg, result.hdr ?? {},
                        result.send_callback, result.send_timeout ?? -1);
                    notifyResponseSent(target, after_send, True);
                    if (result.close || isCloseDelimited(result.hdr) || !result.return_to_idle || !sock.isOpen()) {
                        lingeringClose(uh, sock, linfo.listener, cx, target, linfo.ssl ?? False);
                        return;
                    }
                    addIdleConnection(sock, linfo.listener, cx, target, result.ttl ?? DefaultIdleTimeout);
                    return;
                }
                {
                    # Use async poll operation for all other H1 responses
                    AbstractPollOperation send_op = sock.startPollSendHttpResponse(
                        result.code, status_msg, "1.1", result.hdr ?? {},
                        result.body, result.head);
                    hash<HttpActiveConnectionInfo> new_cinfo = <HttpActiveConnectionInfo>{
                        "sock": sock,
                        "listener": linfo.listener,
                        "cx": cx,
                        "target": target,
                        "state": HttpConnectionState::SendStreamResponse,
                        "stream_op": send_op,
                        "ssl": linfo.ssl,
                        "after_send": after_send,
                        "return_to_idle_after_send": exists after_send && !result.close && result.return_to_idle,
                        "ttl": result.ttl ?? DefaultIdleTimeout,
                        "suppress_send_error_log": result.suppress_send_error_log,
                    };
                    hash<HttpActiveConnectionInfo> cinfo = writeResponseEntry(uh, new_cinfo);
                    submitConnectionOp(uh, cinfo);
                    return;
                }
            } catch (hash<ExceptionInfo> ex) {
                logRequest(cx."log-context", LoggerLevel::ERROR, "Error sending HTTP/1.x response for %y: %s",
                    uh, log_get_masked_exception_summary(ex));
                closeUnsentConnection(uh, sock);
                notifyResponseSent(target, after_send, False);
                return;
            }
        }

        # the controller sends no response for the result: a response that the handler thread sent, or one that
        # starts a stream, whose transmission is not observed here, is reported as not sent
        if (after_send) {
            notifyResponseSent(target, after_send, False);
        }

        if (result.close) {
            # the response was sent by the handler thread
            lingeringClose(uh, sock, linfo.listener, cx, target, linfo.ssl ?? False);
            return;
        }

        if (result.streaming) {
            # a stopped controller serves no stream, which no stop would cancel: the connection of a request that is
            # handled after the stop (a queued task of the handler pool that its stop runs) is closed, and its stream
            # ends, as a stop ends the streams that it finds (qore#8097)
            if (has_been_stopped) {
                closeUnsentConnection(uh, sock);
                dispatchSseStreamEnd(target, result.stream_operation, uh, cx."log-context");
                return;
            }
            if (result.stream_operation instanceof HttpSseStreamPollOperation) {
                # before the controller polls the stream; the connection serves nothing else and has no limit of its own
                cast<HttpSseStreamPollOperation>(result.stream_operation).setHeartbeatRunner(
                    getSseHeartbeatRunner(target, NOTHING, NOTHING, NOTHING, cx."log-context"));
            }
            # For H1 SSE/WS: send HTTP response headers via async poll operation
            # before entering streaming mode
            string stream_state = result.stream_type;
            if (result.code) {
                try {
                    string status_msg = result.status_message ?? HttpServer::HttpCodes{result.code} ?? "OK";
                    AbstractPollOperation send_op = sock.startPollSendHttpResponse(
                        result.code, status_msg, "1.1", result.hdr ?? {});
                    # Store the streaming op info — handleConnectionResult will
                    # transition to streaming state after the header send completes
                    hash<HttpActiveConnectionInfo> cinfo;
                    {
                        AutoWriteLock al(m_pin);
                        auto new_entry5 = <HttpActiveConnectionInfo>{
                            "sock": sock,
                            "listener": linfo.listener,
                            "cx": cx,
                            "target": target,
                            "state": HttpConnectionState::SendStreamResponse,
                            "stream_op": send_op,
                            "ttl": result.ttl ?? DefaultIdleTimeout,
                            # Store pending streaming info for transition after header send
                            "pending_stream_type": stream_state,
                            "pending_stream_op": result.stream_operation,
                            "ssl": linfo.ssl,
                        };
                        cinfo = putConnUnlocked(uh, new_entry5);
                    }
                    if (draining) {
                        endNewSseStream(cinfo);
                    }
                    submitConnectionOp(uh, cinfo);
                } catch (hash<ExceptionInfo> ex) {
                    logRequest(cx."log-context", LoggerLevel::ERROR, "Error sending SSE response for %y: %s",
                        uh, log_get_masked_exception_summary(ex));
                    closeUnsentConnection(uh, sock);
                    # the stream has ended before it started
                    dispatchSseStreamEnd(target, result.stream_operation, uh, cx."log-context");
                }
            } else {
                hash<HttpActiveConnectionInfo> cinfo;
                {
                    AutoWriteLock al(m_pin);
                    auto new_entry6 = <HttpActiveConnectionInfo>{
                        "sock": sock,
                        "listener": linfo.listener,
                        "cx": cx,
                        "target": target,
                        "state": stream_state,
                        "stream_op": result.stream_operation,
                        "ttl": result.ttl ?? DefaultIdleTimeout,
                        "ssl": linfo.ssl,
                    };
                    cinfo = putConnUnlocked(uh, new_entry6);
                }
                if (draining) {
                    endNewSseStream(cinfo);
                }
                submitConnectionOp(uh, cinfo);
            }
            return;
        }

        if (result.return_to_idle) {
            # Opt 5: reuse the keep-alive operation for persistent socket registration
            *HttpKeepAlivePollOperation reuse_op = linfo.keep_alive_op;
            addIdleConnection(sock, linfo.listener, cx, target,
                result.ttl ?? DefaultIdleTimeout, reuse_op);
        }
    }

    #! Writes the entry of a connection whose HTTP/1.x response is sent, or waits to be sent
    /** If a process-wide registration accepted this object, its connections are part of a registered object, which
        refuses the after_send callback of a sandboxed Program.  The response is then sent without the callback, as over
        HTTP/2 and HTTP/3 (see @ref watchMultiplexedResponseSend()): the refusal is logged, and the callback is called
        once with @ref False "False", as no result of the transmission is known (qore#9746).  Any other error is
        raised, also the refusal of another value of the entry.

        @param uh the key of the connection's entry
        @param entry the entry
        @param unless_stopped if @ref True "True", the socket is closed and no entry is written if the controller is
        stopping or was stopped

        @return the entry written, which has no \c after_send if it was refused, or @ref nothing "nothing" if
        \a unless_stopped is @ref True "True" and the controller was stopped
    */
    private *hash<HttpActiveConnectionInfo> writeResponseEntry(string uh, hash<HttpActiveConnectionInfo> entry,
            bool unless_stopped = False) {
        *Priv::HttpAfterSendHolder refused;
        *hash<ExceptionInfo> refusal;
        *hash<HttpActiveConnectionInfo> rv;
        try {
            rv = writeResponseEntryIntern(uh, entry, unless_stopped);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-REGISTRATION-ERROR" || !entry.after_send) {
                rethrow;
            }
            refusal = ex;
            refused = remove entry.after_send;
        }
        if (refusal) {
            # raises the exception again if the callback was not the reason
            rv = writeResponseEntryIntern(uh, entry, unless_stopped);
            logRequest(entry, LoggerLevel::ERROR,
                "cannot report the transmission result of the response for %y to its "
                "after_send callback: %s", uh, log_get_masked_exception_summary(refusal));
            dispatchResponseSendResult(entry.target, refused, False);
        }
        return rv;
    }

    #! Writes the entry; see writeResponseEntry()
    private *hash<HttpActiveConnectionInfo> writeResponseEntryIntern(string uh, hash<HttpActiveConnectionInfo> entry,
            bool unless_stopped) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoWriteLock al(m_pin);
        if (unless_stopped && (stopping || has_been_stopped)) {
            # the connection is closed, as during the stop
            try { entry.sock.close(); } catch () {}
            return NOTHING;
        }
        return putConnUnlocked(uh, entry);
    }

    #! Reports the transmission result of an HTTP/1.x response to its after_send callback, if any
    /** Only the first report of a holder's result calls its callback (see dispatchResponseSendResult()).

        @param target the async target of the connection
        @param after_send the holder of the result's after_send callback, if it has one
        @param sent @ref True "True" if the response was sent, @ref False "False" if not
    */
    private notifyResponseSent(HttpAsyncTarget target, *Priv::HttpAfterSendHolder after_send, bool sent) {
        if (after_send) {
            dispatchResponseSendResult(target, after_send, sent);
        }
    }

    #! Ends an HTTP/1.x connection whose response this handler-pool thread sent itself, or failed to send, and whose
    #! target was deleted meanwhile (qore#8116)
    /** An InputStream response that the I/O thread cannot send is sent by the handler-pool thread, whose stream code
        can delete the target.  The result of the response is reported (the after_send callback runs once, as it
        must).  A response that was sent completely ends the connection, which cannot be kept without its target, with
        a lingering close, so that the client gets the whole response: an immediate close with unread data from the
        client (a pipelined request, for example) resets the connection, which can cut the response off; the socket of
        a response that failed was closed already.  A target that answers nothing (Priv::DeletedTargetRefusal) takes
        the deleted one's place in the report and in the connection's entry, as neither can have no target.  A method
        of its own, so that the path of the response has no code for this case; raises no exception

        Also called for a response whose target was deleted while it waited for its delay, which is not sent
        (qore#10149)

        @param uh the connection's unique hash
        @param sock the connection's socket
        @param linfo the connection (hash<HttpActiveConnectionInfo>)
        @param cx the connection's context
        @param after_send the holder of the result's after_send callback, if it has one
        @param sent @ref True if the response was sent, @ref False if its send failed (the socket was closed then)
    */
    private:internal endStreamedResponseOfDeletedTarget(string uh, Socket sock, auto linfo, hash<auto> cx,
            *Priv::HttpAfterSendHolder after_send, bool sent) {
        logRequest(cx."log-context", LoggerLevel::DEBUG,
            "the async target of %y was deleted before its response was complete: "
            "the connection is closed", uh);
        *HttpAsyncTarget target;
        try {
            target = new Priv::DeletedTargetRefusal(self);
            notifyResponseSent(target, after_send, sent);
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cx."log-context", LoggerLevel::ERROR,
                "cannot report the result of the response of %y, whose async target was "
                "deleted: %s", uh, log_get_masked_exception_summary(ex));
        }
        if (!sent) {
            return;
        }
        try {
            if (target) {
                lingeringClose(uh, sock, linfo.listener, cx, target, linfo.ssl ?? False);
                return;
            }
        } catch () {
        }
        try { sock.close(); } catch () {}
    }

    #! Handles idle timeout
    private handleIdleTimeout(string uh, hash<HttpActiveConnectionInfo> cinfo) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logIntern(LoggerLevel::DEBUG, "Idle timeout: %y", uh);

        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
        }

        try {
            cinfo.target.onIdleTimeout(cinfo.sock, cinfo.listener, cinfo.cx);
        } catch (hash<ExceptionInfo> ex) {
            logIntern(LoggerLevel::ERROR, "onIdleTimeout callback threw for %s: %s", uh,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Handles data ready on idle connection
    private handleIdleDataReady(string uh, hash<HttpActiveConnectionInfo> cinfo) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logIntern(LoggerLevel::DEBUG, "Data ready on idle: %y", uh);

        # the run of the controller that the check is made in (see submitCountedConnectionOp())
        int gen;
        # Opt 4: merge state update + stopping check into a single lock scope
        {
            AutoWriteLock al(m_pin);
            if (stopping || !connections.hasKey(uh)) {
                remove connections{uh};
                try { cinfo.sock.close(); } catch () {}
                return;
            }
            # Cast to typed hash to update fields and assign back
            hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
            conn_info.state = HttpConnectionState::ReadHeader;
            cinfo = putConnUnlocked(uh, conn_info);
            # a stop waits for the submission (qore#8097)
            submitting.inc();
            gen = start_gen;
        }

        submitConnectionOpUnlocked(uh, cinfo, gen);
    }

    #! Handles connection closed
    private handleConnectionClosed(string uh, hash<HttpActiveConnectionInfo> cinfo) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logRequest(cinfo, LoggerLevel::INFO, "Connection closed: %y", uh);

        signalPersistentQueuesForConnection(uh);

        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
            # a WebSocket connection's drain state (see registerH1WebSocketConnection())
            if (conn_states) {
                remove conn_states{uh};
            }
        }
        # an SSE stream whose response headers could not be sent has ended; checked here, as every connection ends here
        if (cinfo.pending_stream_op || cinfo.state == HttpConnectionState::Sse) {
            endConnectionSseStream(uh, cinfo);
        }

        # Do NOT cancel the shared UDP socket for HTTP/3 connections — the
        # socket is shared across all QUIC sessions and cancelling it would
        # break other sessions' I/O.  HTTP/3 cleanup is handled by removing
        # the connection entry; the poll operation continues for other sessions.
        if (cinfo.state == HttpConnectionState::Http3
                || cinfo.state == HttpConnectionState::Http3Sending) {
            return;
        }

        # Cancel the poll operation from the I/O controller cache to release socket reference
        try {
            controller.cancel(cinfo.sock);
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::DEBUG, "Error cancelling operation for %y: %s", uh,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Runs the close callback of an HTTP/1.x SSE stream that ended without a disconnect
    /** A stream also ends with a connection error, a failed send of its response headers, the removal of its listener
        or a stop of the controller; its close callback (see
        @ref HttpSseStreamPollOperation::setCloseCallback()) must run then too, or the handler keeps the connection
        registered and an event source is never stopped (qore#5758).  The callback is taken from the operation, so it
        runs at most once; it runs on a thread of the handler pool, or, if the pool does not take it (when it is
        stopping), on a thread of its own, and in the calling thread if no thread can be started.

        @param target the async target of the connection
        @param op the connection's operation; nothing is done unless it is an SSE stream operation
        @param uh the connection's unique hash, for logging
        @param log_context the object with the log value of the request that set up the stream, if any
    */
    private dispatchSseStreamEnd(*HttpAsyncTarget target, *AbstractPollOperation op, string uh, auto log_context) {
        if (!(op instanceof HttpSseStreamPollOperation)) {
            return;
        }
        *code<nothing()> cb;
        try {
            cb = cast<HttpSseStreamPollOperation>(op).takeCloseCallback();
        } catch (hash<ExceptionInfo> ex) {
            logRequest(log_context, LoggerLevel::ERROR, "cannot take the SSE close callback for %s: %s", uh,
                log_get_masked_exception_summary(ex));
            return;
        }
        if (!cb) {
            return;
        }
        # the call is created by another method, so that this frame keeps no reference to the callback, which is
        # handed over to the thread that runs it (qore#7986)
        runOnHandlerPool(target, getSseCloseCall(remove cb, uh, log_context));
    }

    #! Has the close notifier of a multiplexed SSE stream tear the stream down when the server ends it (qore#8903)
    /** HTTP/2 and HTTP/3 report to the notifier only an end of the stream that the peer causes: a stream that the
        server resets or ends itself (@ref AbstractSseConnection::abort(), @ref AbstractSseConnection::close(), as
        when the SSE handler stops the connection) would stay registered with its handler until the client closed
        the stream or the connection.  The end is reported on the thread that ends the stream, which can hold locks
        (the SSE handler's lock in ServerSentEventHandler::stopOne(), for example), so the notifier runs on the
        handler pool, like the close callback of an HTTP/1.x stream (see dispatchSseStreamEnd()).

        The teardown never runs in the thread that ends the stream: when the handler pool refuses it (it is stopping)
        and no thread can be started, it is not run, which is logged; the notifier then stays registered, and the
        stream is torn down when its connection closes, whose end is reported to every stream of the connection.

        @param target the async target of the request that set up the stream
        @param sse the SSE stream
        @param notifier the close notifier of the stream, which is registered with the poll operation
        @param log_context the object with the log value of the request that set up the stream, if any
    */
    private:internal watchSseServerEnd(*HttpAsyncTarget target, AbstractSseConnection sse,
            SseStreamCloseNotifier notifier, auto log_context) {
        sse.setServerEndCallback(getSseServerEndCallback(target, notifier, log_context));
    }

    #! Returns the object with which an event stream has its heartbeat message callback called on the handler pool
    /** The callback is code of the handler: it must not run on the threads that call the callbacks of the I/O
        controller, which all connections of the process share.  The object has opaque references only, as the stream
        can outlive the controller.

        @param target the async target of the request that set up the stream
        @param sock the socket of the connection (HTTP/2) or of the listener (HTTP/3); no value for HTTP/1.x
        @param listener the listener of the connection
        @param quic_session_id the connection's session ID (HTTP/3)
        @param log_context the object with the log value of the request that set up the stream, if any
    */
    private:internal Priv::SseHeartbeatRunner getSseHeartbeatRunner(HttpAsyncTarget target, *Socket sock,
            *HttpServer::HttpListenerInterface listener, *int quic_session_id, auto log_context) {
        hash<auto> refs;
        refs.log_context = log_context;
        refs.ctrl @= self;
        refs.target @= target;
        refs.sock @= sock;
        refs.listener @= listener;
        return HttpAsyncSocketIoController::makeSseHeartbeatRunner(refs, quic_session_id);
    }

    #! Static, so that the closure has no reference to the controller
    private:internal static Priv::SseHeartbeatRunner makeSseHeartbeatRunner(hash<auto> refs, *int quic_session_id) {
        return new Priv::SseHeartbeatRunner(bool sub (code<nothing()> body, code<nothing()> abort) {
            *HttpAsyncSocketIoController ctrl = refs.ctrl;
            *HttpAsyncTarget target = refs.target;
            if (!ctrl || !target) {
                return False;
            }
            *Socket sock = refs.sock;
            *HttpServer::HttpListenerInterface listener = refs.listener;
            try {
                return ctrl.submitStreamCall(target, body, abort, sock, listener, quic_session_id, False);
            } catch (hash<ExceptionInfo> ex) {
                ctrl.logRequest(refs.log_context, LoggerLevel::WARN,
                    "no handler thread for the heartbeat message callback of an event "
                    "stream; the stream sends its fixed message: %s", log_get_masked_exception_summary(ex));
                return False;
            }
        });
    }

    #! Returns the code that removes the registrations of an SSE stream that has ended: its listener's and the
    #! controller's (see registerSseStream())
    /** Created by a method of its own, so that the code refers to the stream only by its ID
    */
    private:internal code<nothing()> getSseDeregistration(string uh, AbstractSseConnection sse,
            code<nothing()> deregister) {
        string id = get_object_unique_hash(sse);
        return sub () {
            on_exit deregisterSseStream(uh, id);
            deregister();
        };
    }

    #! Returns the server-end callback of an SSE stream for watchSseServerEnd()
    /** Created by a method of its own, so that the frame of the caller keeps no reference to it
    */
    private:internal code<nothing()> getSseServerEndCallback(*HttpAsyncTarget target,
            SseStreamCloseNotifier notifier, auto log_context) {
        return sub () {
            # the end of the stream is reported in its close() or abort(), which never raises an exception because
            # of it: a failure to hand the teardown over is logged here; the teardown must not run in this thread,
            # which can hold the lock that it takes (the SSE handler's lock in ServerSentEventHandler::stopOne())
            try {
                runOnHandlerPool(target, getSseServerEndCall(notifier), False);
            } catch (hash<ExceptionInfo> ex) {
                logRequest(log_context, LoggerLevel::ERROR,
                    "cannot hand over the teardown of an SSE stream that the server ended; "
                    "it is torn down when its connection closes: %s", log_get_masked_exception_summary(ex));
            }
        };
    }

    #! Returns the call that tears down an SSE stream that the server ended; see watchSseServerEnd()
    private:internal static code<nothing()> getSseServerEndCall(SseStreamCloseNotifier notifier) {
        return sub () {
            notifier.notifyIo();
        };
    }

    #! Returns the call of the close callback of an SSE stream, which logs an exception that the callback raises
    private:internal code<nothing()> getSseCloseCall(code<nothing()> cb, string uh, auto log_context) {
        return sub () {
            try {
                cb();
            } catch (hash<ExceptionInfo> ex) {
                logRequest(log_context, LoggerLevel::ERROR, "SSE close callback threw for %s: %s", uh,
                    log_get_masked_exception_summary(ex));
            }
        };
    }

    #! Ends the SSE stream of a connection that has been removed, if it has one; see dispatchSseStreamEnd()
    /** Called on every path that removes a connection: an HTTP/1.x SSE stream is the connection's operation, or its
        pending operation while its response headers are being sent.  The response whose send the connection waited
        for, if its result was not reported, was not sent: its after_send callback is called with
        @ref False "False" on the handler pool, which releases it there (qore#7989).
    */
    private endConnectionSseStream(string uh, *hash<HttpActiveConnectionInfo> cinfo) {
        if (!cinfo) {
            return;
        }
        if (cinfo.after_send) {
            dispatchResponseSendResult(cinfo.target, cinfo.after_send, False);
        }
        dispatchSseStreamEnd(cinfo.target, cinfo.stream_op, uh, cinfo.cx."log-context");
        dispatchSseStreamEnd(cinfo.target, cinfo.pending_stream_op, uh, cinfo.cx."log-context");
    }

    #! Reports to the notifier of a request whose connection stays open that the request has returned
    /** Called right after the target's @ref HttpAsyncTarget::onHttpRequest() "onHttpRequest()" has returned a result
        with a \c persistent_request_end; the end of the connection is then reported to the target's
        @ref HttpAsyncTarget::onPersistentRequestEnd() "onPersistentRequestEnd()" on a thread of the handler pool.
        A cancellation of the thread does not end this, as the notifier is told only once; if no thread can be started
        for the report, it runs in the calling thread with the cancellation deferred.

        @param target the target that handled the request; no value if it was deleted (a deleted object is no value
        for a class type, qore#7760), as the request's handler can do (qore#7996): it is then not notified
        @param info the information that the target was given
        @param pend the request's notifier
    */
    private persistentRequestReturned(*HttpAsyncTarget target, hash<HttpConnectionInfo> info,
            HttpPersistentRequestEnd pend) {
        if (!target) {
            return;
        }
        defer_thread_cancel(sub () {
            pend.requestReturned(target, info, sub (code<nothing()> c) {
                # the code is handed over (qore#7986)
                runOnHandlerPool(target, remove c);
            });
        });
    }

    #! Runs code on a thread of the handler pool, on a thread of its own if the pool does not take it (when it is
    #! stopping), or in the calling thread if no thread can be started (unless \a run_here is False)
    /** For code that must run exactly once, such as the end of a stream.  The caller hands the code over
        (<tt>remove</tt>): a task of the handler pool that runs it releases it, not the calling thread (qore#7986).

        @param target the async target whose dispatch hooks wrap the code on the handler pool; if no value, the code
        runs on a thread of its own
        @param c the code
        @param run_here if @ref False "False", the code never runs in the calling thread: when no thread can be
        started, it is released without being run and the exception is raised (qore#8903)

        @throw any exception raised by the start of a thread when \a run_here is @ref False "False"
    */
    private:internal runOnHandlerPool(*HttpAsyncTarget target, code<nothing()> c, bool run_here = True) {
        # work of the module cleanup that runs this code on another thread hands itself over to it (qore#7239,
        # qore#7339); code that cannot run on another thread (qore#7056) is then refused here, in the caller, which
        # passes only code of this module; the code is handed over to the wrapper, so that this frame keeps no
        # reference to it
        *code<nothing()> w = AsyncIoController::wrapModuleCleanupWork(remove c);
        if (target) {
            # the code is handed over to the task that runs it, and given back only if the submission fails
            # (qore#7986)
            *code<nothing()> unsubmitted;
            try {
                submitToHandlerPoolOrGiveBack(target, remove w, \unsubmitted);
                return;
            } catch (hash<ExceptionInfo> ex) {
                # the pool is stopping: run it on a thread of its own
                w = remove unsubmitted;
                if (!w) {
                    # a task took the code: it runs there
                    return;
                }
            }
        }
        try {
            background w();
        } catch () {
            if (!run_here) {
                rethrow;
            }
            # no thread can be started (a thread limit): the code must still run, so it runs here
            w();
        }
    }

    #! Runs code on a thread of its own, or in the calling thread if no thread can be started
    private:internal runOnThreadOfItsOwn(code<nothing()> c) {
        # work of the module cleanup that runs this code on another thread hands itself over to it (qore#7239,
        # qore#7339); code that cannot run on another thread (qore#7056) is then refused here, in the caller, which
        # passes only code of this module
        c = AsyncIoController::wrapModuleCleanupWork(c);
        try {
            background c();
        } catch () {
            # no thread can be started (a thread limit): the code must still run, so it runs here
            c();
        }
    }

    #! Notifies the stream listeners of an HTTP/2 connection that the connection has ended
    /** A connection whose operation is canceled (by the removal of its listener or a stop of the controller) or
        fails ends its streams as a connection close does (see handleHttp2ConnectionClosed()): an SSE stream's close
        notifier or a WebSocket stream processor learns of the end only from its listener (qore#5758).  The streams
        of an HTTP/3 listener share the listener's operation, and are notified when the listener is removed (see
        notifyH3StreamsEnded()).

        The listeners run user code (a WebSocket stream's close hooks), so they are notified on a thread of their own
        (see runOnThreadOfItsOwn()), not on the calling controller worker or stopping thread.  Not on the handler
        pool: a WebSocket stream over HTTP/2 or HTTP/3 holds a thread of the pool until its listener is notified, so
        with every thread of the pool held by such streams, a notification queued on the pool would never run.

        @param op the connection's operation; nothing is done unless it is an HTTP/2 connection operation
    */
    private notifyH2StreamsEnded(*AbstractPollOperation op) {
        if (op instanceof Http2PollOperation) {
            Http2PollOperation h2op = cast<Http2PollOperation>(op);
            if (h2op.needsStreamCloseNotification()) {
                startStreamsClosed(h2op);
            }
        }
    }

    #! Notifies the stream listeners of an HTTP/3 listener that its operation has ended
    /** @param h3op the listener's operation; nothing is done unless it is an HTTP/3 listener that has one
    */
    private notifyH3StreamsEnded(*Http3ServerPollOperation h3op) {
        if (h3op && h3op.needsStreamCloseNotification()) {
            # on a thread of its own, as for HTTP/2 (see notifyH2StreamsEnded())
            startStreamsClosed(h3op);
        }
    }

    #! Handles SSE disconnect
    /** Controller bookkeeping (state removal, socket close) runs synchronously on
        the calling thread; the user-visible \c onSseDisconnect callback is hopped
        onto a handler-pool thread via @ref submitToHandlerPool() so that user
        code never runs on the AsyncSocketIo callback dispatcher worker (which
        would risk deadlocks and bypass per-dispatch context setup).
    */
    private handleSseDisconnect(string uh, hash<HttpActiveConnectionInfo> cinfo,
            HttpSseStreamPollOperation op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logRequest(cinfo, LoggerLevel::INFO, "SSE disconnect: %y", uh);

        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
        }

        # Close through the controller after the SSE poll result has returned.
        # This avoids re-entering synchronous close/cancel from the poll
        # operation's own in-flight continuePoll() worker.
        try {
            cinfo.sock.close();
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::DEBUG, "Error closing SSE socket for %y: %s", uh,
                log_get_masked_exception_summary(ex));
        }

        # the stream's close callback runs exactly once, also when the pool no longer takes tasks
        dispatchSseStreamEnd(cinfo.target, op, uh, cinfo.cx."log-context");

        # Extract fields into locals so the handler-pool closure does not capture cinfo.conn_slot
        HttpAsyncTarget sse_target = cinfo.target;
        Socket sse_sock = cinfo.sock;
        *HttpServer::HttpListenerInterface sse_listener = cinfo.listener;
        hash<auto> sse_cx = cinfo.cx;
        try {
            submitToHandlerPool(sse_target, sub () {
                try {
                    sse_target.onSseDisconnect(sse_sock, sse_listener, sse_cx);
                } catch (hash<ExceptionInfo> ex) {
                    logRequest(cinfo, LoggerLevel::ERROR, "onSseDisconnect callback threw for %s: %s",
                        uh, log_get_masked_exception_summary(ex));
                }
            });
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::ERROR, "Failed to submit onSseDisconnect for %y: %s",
                uh, log_get_masked_exception_summary(ex));
        }
    }

    #! Handles WebSocket close
    /** Controller bookkeeping (state removal, poll-operation cancel) runs
        synchronously on the calling thread; the user-visible \c onWebSocketClose
        callback is hopped onto a handler-pool thread via
        @ref submitToHandlerPool() so that user code never runs on the
        AsyncSocketIo callback dispatcher worker (which would risk deadlocks
        and bypass per-dispatch context setup).  The close code/reason are
        captured before the submission so they remain available even if \c op
        is recycled before the handler runs.
    */
    private handleWebSocketClose(string uh, hash<HttpActiveConnectionInfo> cinfo,
            HttpWebSocketPollOperation op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        int close_code = op.getCloseCode();
        string close_reason = op.getCloseReason();
        logRequest(cinfo, LoggerLevel::INFO, "WebSocket close: %y (code: %d)", uh, close_code);

        {
            AutoWriteLock al(m_pin);
            remove connections{uh};
        }

        # The terminal onComplete() that brought us here has already removed
        # the poll op from the async I/O controller cache and released its
        # socket reference.  Do not send a second cancel here: during teardown
        # it can race with controller autostop and leave the completion worker
        # waiting on a cancel that has no useful work left to do.

        # Extract fields into locals so the handler-pool closure does not capture cinfo.conn_slot
        HttpAsyncTarget ws_target = cinfo.target;
        Socket ws_sock = cinfo.sock;
        *HttpServer::HttpListenerInterface ws_listener = cinfo.listener;
        hash<auto> ws_cx = cinfo.cx;
        try {
            submitToHandlerPool(ws_target, sub () {
                try {
                    ws_target.onWebSocketClose(ws_sock, close_code, close_reason,
                        ws_listener, ws_cx);
                } catch (hash<ExceptionInfo> ex) {
                    logRequest(cinfo, LoggerLevel::ERROR, "onWebSocketClose callback threw for %s: %s",
                        uh, log_get_masked_exception_summary(ex));
                }
            });
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::ERROR, "Failed to submit onWebSocketClose for %y: %s",
                uh, log_get_masked_exception_summary(ex));
        }
    }

    #! Handles HTTP/2 request ready
    /** All HTTP/2 connections use the multiplexed path: h2op stays on the I/O thread
        at all times.  When a request completes:
        1. The I/O thread extracts the request data and immediately re-submits h2op
           for continued reading (via continueReading() + submitConnectionOp).
        2. The request is dispatched to a handler_pool worker thread.
        3. The handler thread processes the request and submits a response via
           submitHttp2Response() (for regular requests) or manages the stream
           directly (for WebSocket/SSE/streaming).
        4. The I/O thread drives h2op (reading) and any pending sends simultaneously
           via event-union polling (POLLIN|POLLOUT).

        This allows true HTTP/2 multiplexing: multiple requests, WebSocket streams,
        SSE streams, and streaming responses can all coexist on a single connection.
    */
    private handleHttp2RequestReady(string uh, hash<HttpActiveConnectionInfo> cinfo,
            Http2PollOperation h2op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        *hash<auto> request = h2op.getOutput();
        if (!request) {
            # Could be a protocol-level rejection (RST_STREAM for invalid CONNECT, etc.)
            # or an empty read — continue reading instead of closing
            h2op.continueReading();
            hash<HttpActiveConnectionInfo> new_cinfo;
            {
                AutoWriteLock al(m_pin);
                # Check if connection still exists
                if (!connections.hasKey(uh)) {
                    try { cinfo.sock.close(); } catch () {}
                    return;
                }
                # Cast to typed hash to update fields and assign back
                hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                conn_info.stream_op = h2op;
                conn_info.state = HttpConnectionState::Http2;
                new_cinfo = putConnUnlocked(uh, conn_info);
            }
            submitConnectionOp(uh, new_cinfo);
            return;
        }

        int stream_id = request.stream_id;
        # the request gets an object for its log value; the entry of the connection does not have it
        if (log_callback) {
            cinfo.cx = getRequestContext(cinfo.cx);
        }

        # Check for RFC 8441 extended CONNECT over HTTP/2 (CONNECT with :protocol)
        bool is_extended_connect = request.method == "CONNECT" &&
            request.headers.":protocol".val();
        bool is_websocket_connect = is_extended_connect &&
            request.headers.":protocol" == "websocket";

        if (is_extended_connect) {
            logRequest(cinfo, LoggerLevel::DEBUG, "HTTP/2 extended CONNECT (%s): %y stream=%d %s",
                getLogRequestField(request.headers.":protocol"), uh, stream_id,
                getLogRequestPath(request.path));
            handleHttp2ExtendedConnect(uh, cinfo, h2op, request, stream_id,
                is_websocket_connect);
            return;
        }

        # Multiplexed path: h2op stays on the I/O thread, handler sends response via
        # submitHttp2Response() — supports true HTTP/2 multiplexing with all response types
        logRequest(cinfo, LoggerLevel::DEBUG, "HTTP/2 request ready: %y stream=%d %s",
            uh, stream_id, getLogRequestLine(request.method, request.path));

        # Build header hash
        # the fields are given under "headers", and at the top level unless the listener turned it off (the accepted
        # socket has the listener's setting), never with the name of a key of the header (qore#6761)
        bool top_level = cinfo.sock.getHttpFieldsAtTopLevel();
        hash<auto> hdr = http_get_request_header_hash(request.headers, top_level);
        hdr.method = request.method;
        hdr.path = request.path;
        hdr.":authority" = request.authority;
        hdr.":scheme" = request.scheme;
        # the Host field is given at the top level only if the fields are given there (qore#6851)
        if (top_level) {
            hdr.host = request.authority;
        }
        # the authority of the request is its Host field, as it is in an HTTP/1.1 request (qore#6761)
        if (!exists hdr.headers.host && exists request.authority) {
            hdr.headers.host = request.authority;
        }
        hdr.http_version = "HTTP/2";

        # Parse accept-encoding header for compression support
        *list<string> accept_encoding;
        if (*string ae = http_get_list_field(hdr, "accept-encoding")) {
            accept_encoding = map trim($1.split(";")[0]), ae.split(",");
        }

        # In headers-only mode, check if the HEADERS frame itself had END_STREAM.
        # If not, body data is expected and the handler thread gets exclusive socket access.
        # NOTE: We use headers_end_stream (set by C++) rather than isHttp2StreamComplete()
        # because DATA+END_STREAM can arrive in the same receiveData() call as HEADERS,
        # making isHttp2StreamComplete() return True even when body data exists.
        bool body_streaming = request.hdr.toBool()
            && !request.headers_end_stream.toBool();

        # Always resume h2op immediately for multiplexing, including body_streaming requests (qore#9940):
        # in headers_only_mode, Http2Session::onBeginHeadersCallback() already defers per-stream
        # flow-control credit (credit_on_consume = true, qore#9967) while crediting the connection
        # window, so unread DATA on this stream stays bounded by its initial flow-control window
        # (1 MiB default) without stalling other streams or control frames on the connection.
        # The try/catch below is retained defensively in case h2op is already active in READING state.
        try {
            h2op.continueReading();
            hash<HttpActiveConnectionInfo> new_cinfo;
            {
                AutoWriteLock al(m_pin);
                if (!connections.hasKey(uh)) {
                    try { cinfo.sock.close(); } catch () {}
                    return;
                }
                hash<HttpActiveConnectionInfo> conn_info_upd =
                    cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                conn_info_upd.stream_op = h2op;
                conn_info_upd.state = HttpConnectionState::Http2;
                new_cinfo = putConnUnlocked(uh, conn_info_upd);
            }
            submitConnectionOp(uh, new_cinfo);
        } catch () {
            # Defensive guard: if h2op is already in READING state on the controller,
            # proceed to dispatch the request handler below
        }

        string dispatch_uh = uh;
        int dispatch_stream_id = stream_id;
        Socket dispatch_sock = cinfo.sock;
        HttpAsyncTarget dispatch_target = cinfo.target;
        *HttpServer::HttpListenerInterface dispatch_listener = cinfo.listener;
        hash<auto> dispatch_cx = cinfo.cx;
        auto log_context = dispatch_cx."log-context";
        bool dispatch_ssl = cinfo.ssl;
        Http2PollOperation dispatch_h2op = h2op;
        hash<HttpActiveConnectionInfo> dispatch_cinfo = <HttpActiveConnectionInfo>{
            "sock": dispatch_sock,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "target": dispatch_target,
            "state": HttpConnectionState::Http2,
            "stream_op": dispatch_h2op,
            "is_http2": True,
            "ssl": dispatch_ssl,
        };

        # Server-owned body Queue created on this trusted dispatch thread (and marked registered when the controller
        # is host-owned) so sandboxed handlers of a registered server can obtain it via open_body_queue() and only
        # read it, without pre-registering it on dispatch_h2op before the handler chooses open_body_queue() vs
        # register_body_queue() (qore#9767).  Bounded by max_body_queue_size (default 64) so HTTP/2 stream
        # flow-control backpressure bounds memory without blocking the I/O thread even if max_request_body_size is 0.
        *Queue server_body_queue;
        *Queue custom_body_queue;
        *Counter body_queue_once;
        *Mutex body_queue_m;
        bool connection_sandboxed = False;
        if (body_streaming) {
            # Remember whether the connection's own dispatch thread is sandboxed (e.g. a listener added by sandboxed
            # code): if so, never arm or use the server's authority for body-queue operations so the connection stays
            # in its listener's sandbox (qore#9767).
            connection_sandboxed = SandboxManager::isSandboxed();
            server_body_queue = new Queue(max_body_queue_size);
            body_queue_once = new Counter(1);
            body_queue_m = new Mutex();
            if (server_register_body_queue_call && !connection_sandboxed) {
                SandboxManager::checkProcessWideRegistrationOf("HttpAsyncSocketIoController::body_queue",
                    server_body_queue);
            }
        }

        # Lazily allocated only if this stream uses watch_stream_close or register_sse_close_notify
        # (zero per-request allocation on ordinary requests).
        *Priv::StreamListenerSlot stream_slot;

        # Convert HTTP/2 request to HttpConnectionInfo format
        hash<HttpConnectionInfo> conn_info = <HttpConnectionInfo>{
            "sock": dispatch_sock,
            "hdr": hdr,
            "header_info": getStreamSendSettings(dispatch_listener) + {
                "http2": True,
                "stream_id": dispatch_stream_id,
                "accept-encoding": accept_encoding,
                "body": body_streaming ? NOTHING : request.body,
                "body_streaming": body_streaming,
                "headers_end_stream": request.headers_end_stream ?? False,
                "io_wake": sub () { controller.wakeSocket(dispatch_sock); },
                # Reports the transmission result of the response on this stream;
                # see watchMultiplexedResponseSend()
                "watch_response_send": sub (code<nothing(bool)> callback) {
                    watchMultiplexedResponseSend(dispatch_target, remove callback,
                        bool sub (code<nothing(bool)> cb) {
                            return dispatch_h2op.watchResponseSend(dispatch_stream_id, cb);
                        }, log_context);
                },
                "watch_stream_close": code<nothing()> sub (code<nothing()> callback) {
                    Priv::StreamListenerSlot slot = getH2StreamSlot(\stream_slot, dispatch_h2op, dispatch_stream_id);
                    return watchStreamClose(slot, remove callback,
                        bool sub () {
                            return dispatch_h2op.isStreamPeerClosed(dispatch_stream_id);
                        }, log_context);
                },
                "is_stream_peer_closed": bool sub () {
                    return dispatch_h2op.isStreamPeerClosed(dispatch_stream_id);
                },
                # Wires an SSE response stream to the HTTP/2 stream-teardown
                # notification.  HTTP/2 multiplexes streams onto one connection,
                # so neither a socket close nor a failed write can report that
                # this one stream died; see
                # HttpServerAsyncIo::SseStreamCloseNotifier.
                "register_sse_close_notify": sub (object sse_conn) {
                    Priv::StreamListenerSlot slot = getH2StreamSlot(\stream_slot, dispatch_h2op, dispatch_stream_id);
                    int token = slot.reserve();
                    on_error slot.release(token);
                    HttpServerAsyncIo::AbstractSseConnection sse = cast<HttpServerAsyncIo::AbstractSseConnection>(
                        sse_conn);
                    HttpServerAsyncIo::SseStreamCloseNotifier notifier(sse,
                        bool sub () {
                            return dispatch_h2op.isStreamPeerClosed(dispatch_stream_id);
                        },
                        getSseDeregistration(dispatch_uh, sse, sub () {
                            slot.release(token);
                        }));
                    bool drains = registerSseStream(dispatch_uh, dispatch_listener, sse);
                    on_error deregisterSseStream(dispatch_uh, get_object_unique_hash(sse));
                    slot.register(token, notifier);
                    watchSseServerEnd(dispatch_target, sse, notifier, log_context);
                    sse.setHeartbeatRunner(getSseHeartbeatRunner(dispatch_target, dispatch_sock,
                        dispatch_listener, NOTHING, log_context));
                    if (drains) {
                        endDrainingSseStreams((sse,));
                    }
                },
                "register_persistent_queue": sub (string key, Queue q,
                        *code<bool(hash<auto>)> filter, *object owner) {
                    HttpAsyncSocketIoController::checkPersistentQueueKey(key, get_object_unique_hash(dispatch_sock));
                    self.registerPersistentQueue(key, q, filter, owner);
                    # Bind the queue to the H2 connection so libqore delivers a
                    # close signal on peer stream reset, releasing the dedicated
                    # handler thread even though disconnect() does not close a
                    # multiplexed connection (issue #5339).
                    dispatch_h2op.registerPersistentSessionQueue(q);
                },
                "deregister_persistent_queue": sub (string key) {
                    HttpAsyncSocketIoController::checkPersistentQueueKey(key, get_object_unique_hash(dispatch_sock));
                    self.deregisterPersistentQueue(key);
                    dispatch_h2op.deregisterPersistentSessionQueue();
                },
                # Compatibility no-op: HTTP/2 connections now keep reading immediately on HEADERS
                # and bound unconsumed stream data via per-stream flow control (qore#9940).
                "resume_body_streaming": body_streaming ? sub () {} : NOTHING,
                # Async-body opt-in: handlers that want inbound DATA frames
                # delivered via a Qore Queue call this closure with a Queue (a
                # bounded Queue is supported: the I/O thread never waits for
                # room in it).  The I/O thread drains previously-buffered frames
                # into the Queue at registration time and pushes subsequent
                # frames as they arrive; a NOTHING sentinel marks END_STREAM,
                # and a body that ends otherwise (too large, or reset /
                # connection closed before END_STREAM) ends with an error hash
                # with "err" and "desc" keys.  Used by GrpcServerAsync for
                # client-streaming / bidi and to drain the unary request body.
                "open_body_queue": body_streaming ? Queue sub (*int max_size) {
                    bool need_register = False;
                    *Queue existing;
                    {
                        AutoLock al(body_queue_m);
                        if (body_queue_once.getCount() == 0) {
                            existing = custom_body_queue ?? server_body_queue;
                        } else if (!SandboxManager::isSandboxed() && exists max_size
                                && max_size != max_body_queue_size) {
                            Queue q(max_size);
                            dispatch_h2op.registerStreamQueue(dispatch_stream_id, q, NOTHING, True);
                            custom_body_queue = q;
                            body_queue_once.dec();
                            existing = q;
                        } else {
                            body_queue_once.dec();
                            need_register = True;
                        }
                    }
                    if (existing) {
                        return existing;
                    }
                    if (need_register) {
                        try {
                            if (connection_sandboxed) {
                                dispatch_h2op.registerStreamQueue(dispatch_stream_id, server_body_queue, NOTHING, True);
                            } else {
                                registerServerBodyQueue(dispatch_h2op, dispatch_stream_id, server_body_queue);
                            }
                        } catch (hash<ExceptionInfo> ex) {
                            {
                                AutoLock al(body_queue_m);
                                body_queue_once.inc();
                            }
                            rethrow;
                        }
                    }
                    return server_body_queue;
                } : NOTHING,
                "cancel_body_queue": body_streaming ? sub (string err, string desc) {
                    Queue target;
                    {
                        AutoLock al(body_queue_m);
                        target = custom_body_queue ?? server_body_queue;
                    }
                    if (connection_sandboxed) {
                        target.setError(err, desc);
                    } else {
                        cancelServerBodyQueue(target, err, desc);
                    }
                } : NOTHING,
                "register_body_queue": body_streaming ? sub (Queue q) {
                    dispatch_h2op.registerStreamQueue(dispatch_stream_id, q, NOTHING, True);
                } : NOTHING,
            },
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "keep_alive": True,
            "ssl": dispatch_ssl,
        };
        # the character sets and the media type of the request, as for HTTP/1.x (qore#6318, qore#6333)
        conn_info.header_info += Priv::http_request_header_info(hdr);

        # Check for persistent queue — if a dedicated thread is waiting for this
        # connection and the request matches the session filter, route the request
        # to the dedicated thread instead of the pool
        # asked without the mutex first: see the same question for HTTP/3
        if (persistent_queues{dispatch_uh}
                && pushMultiplexedRequest(dispatch_uh, conn_info, dispatch_stream_id,
                    conn_info.header_info.resume_body_streaming)) {
            return;
        }

        # The HTTP server does not interpret any application-specific
        # persistent-session control header.  A request that arrives for a
        # persistent session whose dedicated loop has already deregistered
        # its queue simply falls through to normal handler-pool dispatch;
        # the handler owns the persistent-session protocol and is
        # responsible for responding appropriately (idempotently) to such a
        # request.  The dedicated loop now stays bound for the connection's
        # lifetime for handlers that request it
        # (keepPersistentConnectionDedicated()), so an end-of-session
        # request reaches the live loop and is recognised generically via
        # AbstractHttpRequestHandler::isPersistentSessionEndRequest().

        # A small body that has already arrived completely can skip deferred-body allocation when handler threads
        # are not limited; when handler_threads_limited is set, defer collection on the I/O thread so a slow body
        # does not occupy a limited handler thread while waiting for DATA.
        if (body_streaming && (handler_threads_limited || !dispatch_h2op.isStreamBodyReceived(dispatch_stream_id))
                && canDeferRequestBody(dispatch_target, conn_info)) {
            deferHttp2Request(dispatch_cinfo, conn_info, dispatch_uh, dispatch_stream_id);
            return;
        }
        dispatchHttp2Request(dispatch_cinfo, conn_info, dispatch_uh, dispatch_stream_id, True);
    }

    #! Returns True if the body of the request can be collected before the request is dispatched
    /** An error leaves the decision about the request to its dispatch
    */
    private:internal bool canDeferRequestBody(*HttpAsyncTarget target, hash<HttpConnectionInfo> conn_info) {
        try {
            # the listener is checked again, as the target's code can delete it
            return conn_info.listener && target && target.canDeferRequestBody(conn_info) && conn_info.listener;
        } catch (hash<ExceptionInfo> ex) {
            logRequest(conn_info, LoggerLevel::DEBUG,
                "cannot collect a request body before the dispatch: %s",
                log_get_masked_exception_summary(ex));
            return False;
        }
    }

    #! Tells the target of a request that the request is not handled; the target or the listener can be deleted
    private:internal reportAbortedBody(*HttpAsyncTarget target, hash<HttpConnectionInfo> conn_info, hash<auto> error) {
        try {
            if (target) {
                target.requestBodyAborted(conn_info, error);
            }
        } catch (hash<ExceptionInfo> ex) {
            logRequest(conn_info, LoggerLevel::DEBUG,
                "cannot report an aborted request: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Dispatches an HTTP/2 request when its body has been collected (see HttpServer::DeferredRequestBody)
    private:internal deferHttp2Request(hash<HttpActiveConnectionInfo> dispatch_cinfo,
            hash<HttpConnectionInfo> conn_info, string dispatch_uh, int dispatch_stream_id) {
        Http2PollOperation h2op = cast<Http2PollOperation>(dispatch_cinfo.stream_op);
        # the operations hold this controller until the request has been dispatched
        HttpAsyncSocketIoController ctrl @= self;
        Priv::Http2DeferredBody body(controller, deferred_bodies, dispatch_uh, conn_info.listener, h2op,
                dispatch_cinfo.sock, dispatch_stream_id, sub (hash<auto> error) {
            ctrl.reportAbortedBody(dispatch_cinfo.target, conn_info, error);
        }, sub (Priv::Http2DeferredBody b) {
            # nobody waits for the answer: the request is not handled
            if (b.endAborted()) {
                # also if the report to the target left the thread canceled
                defer_thread_cancel(sub () {
                    try {
                        dispatch_cinfo.sock.cleanupHttp2Stream(dispatch_stream_id);
                    } catch () {}
                });
                return;
            }
            # a target that was deleted while the body arrived (no value) refuses the request (qore#8091)
            if (!dispatch_cinfo.target) {
                b.release();
                ctrl.refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_cinfo.sock, dispatch_stream_id,
                    conn_info, sub () {
                        try {
                            dispatch_cinfo.sock.cleanupHttp2Stream(dispatch_stream_id);
                        } catch () {}
                    });
                return;
            }
            # a copy: the closure must not hold the body, which holds the closure
            hash<HttpConnectionInfo> info = conn_info;
            info.header_info.deferred_body = b;
            ctrl.dispatchHttp2Request(dispatch_cinfo, info, dispatch_uh, dispatch_stream_id);
        });
        body.startTimer();
        h2op.registerStreamListener(dispatch_stream_id, body);
        h2op.registerStreamQueue(dispatch_stream_id, body.getQueue(), NOTHING, True);
    }

    #! Returns the most handler threads of one HTTP/2 or HTTP/3 connection of a listener; 0 = no limit
    private:internal int getMaxConnectionHandlerThreads(*HttpServer::HttpListenerInterface listener) {
        return (listener ? listener.getMaxConnectionHandlerThreads() : NOTHING) ?? max_connection_handler_threads;
    }

    #! Gives an HTTP/2 or HTTP/3 request to the persistent session of its connection
    /** @param key the key of the connection or QUIC session
        @param conn_info the request
        @param stream_id the stream of the request
        @param resume_reading resumes the connection's reads; only for a request with a body

        @return False if there is no such session, or the request is not for it
    */
    private:internal bool pushMultiplexedRequest(string key, hash<HttpConnectionInfo> conn_info, int stream_id,
            *code<nothing()> resume_reading) {
        if (!pushPersistentQueue(key, conn_info.hdr, {
            "type": "request",
            "conn_info": conn_info,
            "stream_id": stream_id,
            "body_streaming": conn_info.header_info.body_streaming,
            "resume_reading": resume_reading,
        })) {
            return False;
        }
        # as in routeRequestToPersistentQueue()
        try {
            logRequest(conn_info, LoggerLevel::DEBUG,
                "%s request routed to persistent queue: %y stream=%d %s",
                conn_info.hdr.http_version, key, stream_id,
                getLogRequestLine(conn_info.hdr.method, conn_info.hdr.path));
        } catch () {
        }
        return True;
    }

    #! Returns the call that gives a request that waits to the persistent session of its connection
    /** Made only for a request that waits, as each request would pay for it otherwise
    */
    private:internal code<bool()> getSessionCode(string key, hash<HttpConnectionInfo> conn_info, int stream_id,
            *code<nothing()> resume_reading) {
        return bool sub () {
            return pushMultiplexedRequest(key, conn_info, stream_id, resume_reading);
        };
    }

    #! Lets a request wait until its connection has a handler thread for it
    /** The caller returns after this call: the request is dispatched when its turn comes, in the context of this call,
        or its stream is ended without it

        @param conn the key of the connection
        @param max the most handler threads of the connection
        @param conn_obj the object that the key was made from
        @param stream the stream of the request
        @param deferred the body of the request, if it was collected
        @param to_session gives the request to the connection's persistent session, if there is one
        @param dispatch dispatches the request; called once at most
    */
    private:internal waitForPlace(string conn, int max, Socket conn_obj, Priv::HttpWaitingStream stream,
            *HttpServer::DeferredRequestBody deferred, *code<bool()> to_session,
            code<nothing(Priv::HttpRequestPlace)> dispatch, bool connect = False) {
        Priv::HttpRequestPlace place(places, conn, conn_obj, max, stream, cast<*Priv::HttpDeferredBody>(deferred),
            to_session, dispatch);
        place.connect = connect;
        if (*string msg = places.wait(place)) {
            logIntern(LoggerLevel::WARN, "%s", msg);
        }
    }

    #! Prepares an HTTP/2 request and submits it to the handler pool
    /** @param dispatch_cinfo the connection of the request
        @param conn_info the request
        @param dispatch_uh the key of the connection
        @param dispatch_stream_id the stream of the request
        @param to_session True if a request that waits is given to the connection's persistent session when there is
        one; not for a request whose body was collected
        @param place the request's place among the handler threads of its connection, if it has waited for one
    */
    private:internal dispatchHttp2Request(hash<HttpActiveConnectionInfo> dispatch_cinfo,
            hash<HttpConnectionInfo> conn_info, string dispatch_uh, int dispatch_stream_id,
            bool to_session = False, *Priv::HttpRequestPlace place) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        Socket dispatch_sock = dispatch_cinfo.sock;
        HttpAsyncTarget dispatch_target = dispatch_cinfo.target;
        Http2PollOperation dispatch_h2op = cast<Http2PollOperation>(dispatch_cinfo.stream_op);
        bool body_streaming = conn_info.header_info.body_streaming;
        *HttpServer::DeferredRequestBody deferred = conn_info.header_info.deferred_body;
        if (!place) {
            if (int max = getMaxConnectionHandlerThreads(conn_info.listener)) {
                place = places.take(dispatch_uh, max, dispatch_sock);
                if (!place) {
                    # the operation holds this controller while the request waits
                    HttpAsyncSocketIoController ctrl @= self;
                    waitForPlace(dispatch_uh, max, dispatch_sock,
                            new Priv::Http2WaitingStream(dispatch_h2op, dispatch_sock, dispatch_stream_id), deferred,
                            to_session
                                ? getSessionCode(dispatch_uh, conn_info, dispatch_stream_id,
                                    conn_info.header_info.resume_body_streaming)
                                : NOTHING, sub (Priv::HttpRequestPlace p) {
                        # a target that was deleted while the request waited (no value) refuses it (qore#8091)
                        if (!dispatch_cinfo.target) {
                            p.release();
                            ctrl.refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id,
                                conn_info, sub () {
                                    if (deferred) {
                                        deferred.release();
                                    }
                                    if (*code<nothing(string, string)> cancel_bq
                                            = conn_info.header_info.cancel_body_queue) {
                                        try {
                                            cancel_bq("HTTP2-REQUEST-ENDED",
                                                sprintf("HTTP/2 request on stream %d has ended", dispatch_stream_id));
                                        } catch () {}
                                    }
                                    dispatch_sock.cleanupHttp2Stream(dispatch_stream_id);
                                });
                            return;
                        }
                        ctrl.dispatchHttp2Request(dispatch_cinfo, conn_info, dispatch_uh, dispatch_stream_id,
                            False, p);
                    });
                    return;
                }
            }
        }
        # the task gives the place of a request that was submitted back
        bool submitted = False;
        on_exit if (place && !submitted) {
            place.handlerReturned();
        }

        # Ends the server-owned body Queue for this stream so unread buffered chunks and the stream's registration
        # are released when the handler finishes (before the response is submitted) as well as on every cleanup path
        # (qore#9767); only created for body_streaming requests
        *code<nothing()> end_body_queue;
        if (body_streaming) {
            end_body_queue = sub () {
                if (*code<nothing(string, string)> cancel_bq = conn_info.header_info.cancel_body_queue) {
                    try {
                        cancel_bq("HTTP2-REQUEST-ENDED",
                            sprintf("HTTP/2 request on stream %d has ended", dispatch_stream_id));
                    } catch () {}
                }
            };
        }

        # Releases the session's record of the stream once the request has been handled (as on HTTP/3): the session
        # keeps a stream that was dispatched with its headers for the handler until then, and the record of a reset by
        # the client for every stream, so without this a long-lived connection would keep one record for every request
        # it served
        # The caller defers the cancellation of the thread: this must also run in a canceled thread
        code<nothing()> cleanup_stream = sub () {
            if (deferred) {
                deferred.release();
            }
            if (end_body_queue) {
                end_body_queue();
            }
            try {
                dispatch_sock.cleanupHttp2Stream(dispatch_stream_id);
            } catch () {}
        };

        # the place of the request while it waits for a thread, if their number has a limit
        *Priv::HttpWaitingRequest waiting;
        # Give the target a protocol-independent admission point before the shared handler queue.
        try {
            *hash<HttpRequestResultInfo> prepared_result;
            if (waiting_requests && !(waiting = waiting_requests.take())) {
                prepared_result = refuseWaitingRequest(conn_info);
            } else {
                prepared_result = dispatch_target.prepareHttpRequest(conn_info);
            }
            if (prepared_result) {
                on_exit defer_thread_cancel(cleanup_stream);
                handleHttp2MultiplexedResult(dispatch_uh, dispatch_cinfo,
                    dispatch_stream_id, prepared_result, place);
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # a target that was deleted (no value) refuses the request (qore#8091)
                if (!dispatch_target) {
                    refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id, conn_info,
                        cleanup_stream);
                    return;
                }
                logRequest(conn_info, LoggerLevel::ERROR,
                    "Error preparing HTTP/2 request stream=%d on %y: %s",
                    dispatch_stream_id, dispatch_uh, log_get_masked_exception_summary(ex));
                try {
                    dispatch_sock.submitHttp2Response(dispatch_stream_id, 500,
                        {"content-type": "text/plain"}, "Internal Server Error");
                } catch () {}
                wakeSocketIfPresent(dispatch_sock, dispatch_uh,
                    "HTTP/2 preparation error response", conn_info);
                cleanup_stream();
            });
            return;
        }

        # Dispatch to handler thread pool (h2op is already active in READING state; qore#9940)
        try {
            if (waiting && deferred) {
                cast<Priv::HttpDeferredBody>(deferred).setWaiting(waiting);
            }
            # a request of the controller: a task that cannot run it cancels its preparation and releases its stream
            # (qore#7011)
            submitTaskOfKind(Priv::HttpHandlerTaskKind::SelfEnding, dispatch_target, sub () {
                # last, also if the end of the request raises an error: the next request of the connection can start
                on_exit if (place) {
                    place.handlerReturned();
                }
                # a thread has the request
                if (waiting) {
                    waiting.started();
                }
                # the connection of the request that this thread runs (see running_stream_conn, qore#7692), cleared
                # when the task ends, in the cleanup block below
                Priv::running_stream_conn = dispatch_uh;
                # the hold of the request's result (see HttpRequestResultInfo::request_hold), released in the cleanup
                # block below once the stream has been cleaned up, while the thread's connection is still set, so that
                # the stop of a destructor of the server that the release runs does not wait for this request
                # (qore#7509)
                *object request_hold;
                # NOTE: on_exit must be at closure scope, so that it runs when the request has been handled
                on_exit {
                    # the connection is cleared last, also when the cleanup or the release of the hold raise an error
                    on_exit Priv::running_stream_conn = NOTHING;
                    defer_thread_cancel(cleanup_stream);
                    remove request_hold;
                }
                if (Priv::aborting_task) {
                    # the task cannot run the request (qore#7011): its controller was deleted, the pool canceled it,
                    # or the target's dispatch context could not be saved; the stream is released by the cleanup
                    # block above
                    HttpAsyncSocketIoController::abortMultiplexedRequest(dispatch_target, conn_info, dispatch_sock);
                    return;
                }
                if (deferred && !defer_thread_cancel(\deferred.take())) {
                    # the client is gone: only the preparation is to be canceled
                    HttpAsyncSocketIoController::abortMultiplexedRequest(dispatch_target, conn_info);
                    return;
                }
                try {
                    hash<HttpRequestResultInfo> result = dispatch_target.onHttpRequest(conn_info);
                    request_hold = result.request_hold;
                    if (result.persistent_request_end) {
                        persistentRequestReturned(dispatch_target, conn_info, result.persistent_request_end);
                    }
                    # End the server-owned body Queue before submitting the response so unread chunks and the
                    # registration are already released when the client receives the response (qore#9767)
                    if (end_body_queue) {
                        end_body_queue();
                    }
                    handleHttp2MultiplexedResult(dispatch_uh, dispatch_cinfo,
                        dispatch_stream_id, result, place);
                } catch (hash<ExceptionInfo> ex) {
                    # also in a canceled thread: the client gets an answer
                    defer_thread_cancel(sub () {
                        # a target that was deleted (no value) refuses the request; the stream is cleaned up when the
                        # task ends (qore#8091)
                        if (!dispatch_target) {
                            refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id,
                                conn_info);
                            return;
                        }
                        logRequest(conn_info, LoggerLevel::ERROR,
                            "Error handling HTTP/2 request stream=%d on %y: %s",
                            dispatch_stream_id, dispatch_uh, log_get_masked_exception_summary(ex));
                        if (end_body_queue) {
                            end_body_queue();
                        }
                        try {
                            dispatch_sock.submitHttp2Response(dispatch_stream_id, 500,
                                {"content-type": "text/plain"},
                                "Internal Server Error");
                        } catch (hash<ExceptionInfo> ex2) {
                            logRequest(conn_info, LoggerLevel::DEBUG,
                                "submitHttp2Response 500 stream=%d failed: %s",
                                dispatch_stream_id, log_get_masked_exception_summary(ex2));
                        }
                        wakeSocketIfPresent(dispatch_sock, dispatch_uh,
                            "HTTP/2 multiplexed handler error response", conn_info);
                    });
                }
            });
            submitted = True;
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # a target that was deleted (no value) cannot take the task, and has no preparation to cancel: the
                # request is refused below with the same response (qore#8091)
                if (!dispatch_target) {
                    startRefusalOfDeletedTarget(dispatch_uh, dispatch_stream_id, conn_info);
                } else {
                    logRequest(conn_info, LoggerLevel::ERROR,
                        "Failed to submit HTTP/2 multiplexed handler for stream=%d "
                        "on %y: %s", dispatch_stream_id, dispatch_uh, log_get_masked_exception_summary(ex));
                    try {
                        # a deleted target has no preparation to cancel (see Priv::HttpTaskHandoff::callTarget())
                        Priv::HttpTaskHandoff::callTarget(dispatch_target,
                            sub () { dispatch_target.cancelPreparedHttpRequest(conn_info); });
                    } catch (hash<ExceptionInfo> cancel_ex) {
                        logRequest(conn_info, LoggerLevel::ERROR,
                            "Failed to cancel HTTP/2 request preparation for stream=%d "
                            "on %y: %s", dispatch_stream_id, dispatch_uh,
                            log_get_masked_exception_summary(cancel_ex));
                    }
                }
                # Send error response for this stream
                try {
                    dispatch_sock.submitHttp2Response(dispatch_stream_id, 503,
                        {"content-type": "text/plain"},
                        "Service Unavailable");
                } catch () {}
                wakeSocketIfPresent(dispatch_sock, dispatch_uh, "HTTP/2 submit failure response",
                    conn_info);
                cleanup_stream();
            });
        }
    }

    #! Handles extended CONNECT over HTTP/2 (RFC 8441) in multiplexed mode
    /** h2op stays on the I/O thread; the extended CONNECT request is dispatched
        to the handler pool like any other request.  The handler returns a
        \c dedicated result, and the socket handler manages the stream directly
        via submitConnectResponse() and sendStreamData().

        A Queue is created internally (unlimited size) and registered with h2op
        so that the I/O controller drains per-stream DATA into the Queue after
        each poll cycle.  The handler reads from the Queue instead of doing
        direct socket I/O, keeping the async I/O path clean and non-blocking.
    */
    private handleHttp2ExtendedConnect(string uh, hash<HttpActiveConnectionInfo> cinfo,
            Http2PollOperation h2op, hash<auto> request, int stream_id,
            bool is_websocket_connect = True) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        logRequest(cinfo, LoggerLevel::DEBUG,
            "HTTP/2 extended CONNECT (%s, multiplexed): %y stream=%d %s",
            getLogRequestField(request.headers.":protocol"), uh, stream_id,
            getLogRequestPath(request.path));

        # Tells the session that the handler is done with the stream once the request has been handled: the session
        # keeps the stream's record while the stream is open, so that its tunnel works after the handler has returned,
        # and releases it when the stream closes; without this a long-lived connection kept one record for every
        # tunnel it served, and its drain and the end of its session after a GOAWAY never completed (qore#7770); it
        # also runs when the dispatch fails before it hands the request over
        Socket cleanup_sock = cinfo.sock;
        code<nothing()> cleanup_stream = sub () {
            # also in a canceled thread
            defer_thread_cancel(sub () {
                try {
                    cleanup_sock.cleanupHttp2Stream(stream_id);
                } catch () {}
            });
        };
        on_error cleanup_stream();

        # Create unlimited Queue for async data delivery to the handler.
        # WebSocket CONNECT takes the C++ WebSocketStreamFrameState fast
        # path — the Queue is populated with one entry per complete
        # WebSocket message (a typed hash), not per raw transport chunk.
        # This eliminates O(N²) Qore-side binary concatenation for large
        # WS messages (mirrors the H3 path).  Non-WS extended-CONNECT
        # tunnels keep the raw-byte Queue contract.
        Queue stream_data_queue();
        bool stream_uses_frame_state = False;
        if (is_websocket_connect) {
            h2op.registerStreamFrameState(stream_id, stream_data_queue);
            stream_uses_frame_state = True;
        } else {
            h2op.registerStreamQueue(stream_id, stream_data_queue);
        }

        string dispatch_uh = uh;
        int dispatch_stream_id = stream_id;
        Socket dispatch_sock = cinfo.sock;
        HttpAsyncTarget dispatch_target = cinfo.target;
        *HttpServer::HttpListenerInterface dispatch_listener = cinfo.listener;
        hash<auto> dispatch_cx = cinfo.cx;
        bool dispatch_ssl = cinfo.ssl;
        Http2PollOperation dispatch_h2op = h2op;

        hash<HttpActiveConnectionInfo> dispatch_cinfo = <HttpActiveConnectionInfo>{
            "sock": dispatch_sock,
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "target": dispatch_target,
            "state": HttpConnectionState::Http2,
            "stream_op": dispatch_h2op,
            "is_http2": True,
            "ssl": dispatch_ssl,
        };

        # Closure for handlers to register a stream data listener.
        # The listener's notifyIo() method is called from the controller's
        # worker pool when the I/O thread drains data to the Queue.
        code<nothing(object)> register_stream_listener = sub (object listener) {
            dispatch_h2op.registerStreamListener(dispatch_stream_id, listener);
        };

        # Continue reading on h2op immediately — the CONNECT stream coexists
        # with other streams on the same connection.  Under the single-owner resume invariant (qore#9399),
        # no other stream's handler completion calls resumeMultiplexedReading() after its own resume, so
        # continueReading() normally succeeds here.  The HTTP2-STATE-ERROR catch below (qore#7354) is
        # retained defensively: if reading were already active, the CONNECT request is still dispatched and
        # the I/O thread is woken to apply the stream registration above.
        bool resumed;
        try {
            dispatch_h2op.continueReading();
            resumed = True;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "HTTP2-STATE-ERROR") {
                rethrow;
            }
            logRequest(cinfo, LoggerLevel::DEBUG,
                "HTTP/2 extended CONNECT: %y stream=%d: reading was resumed already: %s",
                dispatch_uh, dispatch_stream_id, log_get_masked_exception_desc(ex));
        }
        if (resumed) {
            hash<HttpActiveConnectionInfo> new_cinfo;
            {
                AutoWriteLock al(m_pin);
                # Check if connection still exists
                if (!connections.hasKey(dispatch_uh)) {
                    try { dispatch_sock.close(); } catch () {}
                    return;
                }
                # Cast to typed hash to update fields and assign back
                hash<HttpActiveConnectionInfo> conn_info =
                    cast<hash<HttpActiveConnectionInfo>>(connections{dispatch_uh});
                conn_info.stream_op = dispatch_h2op;
                conn_info.state = HttpConnectionState::Http2;
                new_cinfo = putConnUnlocked(dispatch_uh, conn_info);
            }
            submitConnectionOp(dispatch_uh, new_cinfo);
        } else {
            wakeSocketIfPresent(dispatch_sock, dispatch_uh, "HTTP/2 extended CONNECT after a concurrent resume",
                cinfo);
        }

        # Build header hash
        # the fields are given under "headers", and at the top level unless the listener turned it off (the accepted
        # socket has the listener's setting), never with the name of a key of the header (qore#6761)
        bool top_level = cinfo.sock.getHttpFieldsAtTopLevel();
        hash<auto> hdr = http_get_request_header_hash(request.headers, top_level);
        hdr.method = request.method;
        hdr.path = request.path;
        hdr.":authority" = request.authority;
        hdr.":scheme" = request.scheme;
        # the Host field is given at the top level only if the fields are given there (qore#6851)
        if (top_level) {
            hdr.host = request.authority;
        }
        # the authority of the request is its Host field, as it is in an HTTP/1.1 request (qore#6761)
        if (!exists hdr.headers.host && exists request.authority) {
            hdr.headers.host = request.authority;
        }
        hdr.http_version = "HTTP/2";

        # Parse accept-encoding header for compression support
        *list<string> accept_encoding;
        if (*string ae = http_get_list_field(hdr, "accept-encoding")) {
            accept_encoding = map trim($1.split(";")[0]), ae.split(",");
        }

        # Create send-and-wake wrapper for handler threads.
        # Queues data in nghttp2 with transparent backpressure handling,
        # then wakes the I/O controller to flush.  Handlers use this
        # instead of calling sendHttp2StreamData() + io_wake() separately.
        hash<auto> send_settings = getStreamSendSettings(dispatch_listener);
        HttpServer::StreamSendBound send_bound = HttpServer::StreamSendBound::forHeaderInfo(
            HttpServer::StreamInteractiveStallTimeout, send_settings);
        code<nothing(*binary, bool)> send_stream_data = sub (*binary data, bool end_stream = False) {
            send_bound.sendOrReset(dispatch_sock, NOTHING, dispatch_stream_id, data, end_stream,
                sub () { controller.wakeSocket(dispatch_sock); });
        };

        hash<HttpConnectionInfo> conn_info = <HttpConnectionInfo>{
            "sock": dispatch_sock,
            "hdr": hdr,
            "header_info": send_settings + {
                "http2": True,
                "stream_id": dispatch_stream_id,
                "is_extended_connect": True,
                "is_websocket_connect": is_websocket_connect,
                "accept-encoding": accept_encoding,
                "body": request.body,
                "stream_data_queue": stream_data_queue,
                "stream_uses_frame_state": stream_uses_frame_state,
                "register_stream_listener": register_stream_listener,
                # removes the listener of a stream that has ended
                "deregister_stream_listener": sub () {
                    dispatch_h2op.deregisterStreamListener(dispatch_stream_id);
                },
                "send_stream_data": send_stream_data,
                "io_wake": sub () { controller.wakeSocket(dispatch_sock); },
            },
            "listener": dispatch_listener,
            "cx": dispatch_cx,
            "keep_alive": True,
            "ssl": dispatch_ssl,
        };
        if (is_websocket_connect) {
            conn_info.header_info.set_websocket_message_limit = sub (int size) {
                dispatch_h2op.setStreamWebSocketMessageLimit(dispatch_stream_id, size);
            };
        }
        # the character sets and the media type of the request, as for HTTP/1.x (qore#6318, qore#6333)
        conn_info.header_info += Priv::http_request_header_info(hdr);

        dispatchHttp2Connect(dispatch_cinfo, conn_info, dispatch_uh, dispatch_stream_id, dispatch_h2op, cleanup_stream);
    }

    #! Prepares an extended CONNECT request over HTTP/2 and submits it to the handler pool
    /** @param dispatch_cinfo the connection of the request
        @param conn_info the request
        @param dispatch_uh the key of the connection
        @param dispatch_stream_id the stream of the request
        @param dispatch_h2op the operation of the connection
        @param cleanup_stream releases the session's record of the stream once the request has been handled
        @param place the request's place among the handler threads of its connection, if it has waited for one
    */
    private:internal dispatchHttp2Connect(hash<HttpActiveConnectionInfo> dispatch_cinfo,
            hash<HttpConnectionInfo> conn_info, string dispatch_uh, int dispatch_stream_id,
            Http2PollOperation dispatch_h2op, code<nothing()> cleanup_stream, *Priv::HttpRequestPlace place) {
        Socket dispatch_sock = dispatch_cinfo.sock;
        HttpAsyncTarget dispatch_target = dispatch_cinfo.target;
        if (!place) {
            if (int max = getMaxConnectionHandlerThreads(conn_info.listener)) {
                place = places.take(dispatch_uh, max, dispatch_sock, True);
                if (!place) {
                    # the operation holds this controller while the request waits
                    HttpAsyncSocketIoController ctrl @= self;
                    waitForPlace(dispatch_uh, max, dispatch_sock,
                            new Priv::Http2WaitingStream(dispatch_h2op, dispatch_sock, dispatch_stream_id), NOTHING,
                            NOTHING, sub (Priv::HttpRequestPlace p) {
                        # as in dispatchHttp2Request()
                        if (!dispatch_cinfo.target) {
                            p.release();
                            ctrl.refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id,
                                conn_info, cleanup_stream);
                            return;
                        }
                        ctrl.dispatchHttp2Connect(dispatch_cinfo, conn_info, dispatch_uh, dispatch_stream_id,
                            dispatch_h2op, cleanup_stream, p);
                    }, True);
                    return;
                }
            }
        }
        # the task gives the place of a request that was submitted back
        bool submitted = False;
        on_exit if (place && !submitted) {
            place.handlerReturned();
        }

        # the place of the request while it waits for a thread, if their number has a limit
        *Priv::HttpWaitingRequest waiting;
        # Apply the same pre-dispatch admission contract to extended CONNECT requests.
        try {
            *hash<HttpRequestResultInfo> prepared_result;
            if (waiting_requests && !(waiting = waiting_requests.take())) {
                prepared_result = refuseWaitingRequest(conn_info);
            } else {
                prepared_result = dispatch_target.prepareHttpRequest(conn_info);
            }
            if (prepared_result) {
                on_exit cleanup_stream();
                handleHttp2MultiplexedResult(dispatch_uh, dispatch_cinfo,
                    dispatch_stream_id, prepared_result, place);
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # a target that was deleted (no value) refuses the request (qore#8091)
                if (!dispatch_target) {
                    refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id,
                        conn_info, cleanup_stream);
                    return;
                }
                logRequest(conn_info, LoggerLevel::ERROR,
                    "Error preparing HTTP/2 extended CONNECT stream=%d: %s",
                    dispatch_stream_id, log_get_masked_exception_summary(ex));
                try {
                    dispatch_sock.submitHttp2Response(dispatch_stream_id, 500,
                        {"content-type": "text/plain"}, "Internal Server Error");
                } catch () {}
                wakeSocketIfPresent(dispatch_sock, dispatch_uh,
                    "HTTP/2 extended CONNECT preparation error response", conn_info);
                cleanup_stream();
            });
            return;
        }

        # Dispatch to handler thread pool
        try {
            # a request of the controller: a task that cannot run it cancels its preparation and releases its stream
            # (qore#7011)
            submitTaskOfKind(Priv::HttpHandlerTaskKind::SelfEnding, dispatch_target, sub () {
                # last, also if the end of the request raises an error: the next request of the connection can start
                on_exit if (place) {
                    place.handlerReturned();
                }
                # a thread has the request
                if (waiting) {
                    waiting.started();
                }
                # the connection of the request that this thread runs (see running_stream_conn, qore#7692), cleared
                # when the task ends, in the cleanup block below
                Priv::running_stream_conn = dispatch_uh;
                # the session is told that the handler is done with the stream (qore#7770) while the thread's
                # connection is still set, as for the other requests; the connection is cleared last, also when the
                # cleanup raises an error
                on_exit {
                    on_exit Priv::running_stream_conn = NOTHING;
                    cleanup_stream();
                }
                if (Priv::aborting_task) {
                    # the task cannot run the request (qore#7011): its controller was deleted, the pool canceled it,
                    # or the target's dispatch context could not be saved; the stream is released by the cleanup
                    # block above
                    HttpAsyncSocketIoController::abortMultiplexedRequest(dispatch_target, conn_info, dispatch_sock);
                    return;
                }
                try {
                    hash<HttpRequestResultInfo> result = dispatch_target.onHttpRequest(conn_info);
                    if (result.persistent_request_end) {
                        persistentRequestReturned(dispatch_target, conn_info, result.persistent_request_end);
                    }
                    handleHttp2MultiplexedResult(dispatch_uh, dispatch_cinfo,
                        dispatch_stream_id, result, place);
                } catch (hash<ExceptionInfo> ex) {
                    # also in a canceled thread: the client gets an answer
                    defer_thread_cancel(sub () {
                        # a target that was deleted (no value) refuses the request; the stream is cleaned up when the
                        # task ends (qore#8091)
                        if (!dispatch_target) {
                            refuseHttp2RequestOfDeletedTarget(dispatch_uh, dispatch_sock, dispatch_stream_id,
                                conn_info);
                            return;
                        }
                        logRequest(conn_info, LoggerLevel::ERROR,
                            "Error handling HTTP/2 extended CONNECT stream=%d: "
                            "%s", dispatch_stream_id, log_get_masked_exception_summary(ex));
                        # NOTE: do NOT call cinfo.target.onError() here — that closes the shared
                        # connection socket which breaks all other streams.  In HTTP/2 multiplexed
                        # mode, a handler error affects only this stream; send a 500 response.
                        try {
                            dispatch_sock.submitHttp2Response(dispatch_stream_id, 500,
                                {"content-type": "text/plain"},
                                "Internal Server Error");
                        } catch () {}
                        wakeSocketIfPresent(dispatch_sock, dispatch_uh,
                            "HTTP/2 extended CONNECT handler error response", conn_info);
                    });
                }
            });
            submitted = True;
        } catch (hash<ExceptionInfo> ex) {
            # also in a canceled thread: the client gets an answer, and the session releases the stream
            defer_thread_cancel(sub () {
                # a target that was deleted (no value) cannot take the task, and has no preparation to cancel: the
                # request is refused below with the same response (qore#8091)
                if (!dispatch_target) {
                    startRefusalOfDeletedTarget(dispatch_uh, dispatch_stream_id, conn_info);
                } else {
                    logRequest(conn_info, LoggerLevel::ERROR,
                        "Failed to submit HTTP/2 extended CONNECT handler for stream=%d "
                        "on %y: %s", dispatch_stream_id, dispatch_uh, log_get_masked_exception_summary(ex));
                    try {
                        # a deleted target has no preparation to cancel (see Priv::HttpTaskHandoff::callTarget())
                        Priv::HttpTaskHandoff::callTarget(dispatch_target,
                            sub () { dispatch_target.cancelPreparedHttpRequest(conn_info); });
                    } catch (hash<ExceptionInfo> cancel_ex) {
                        logRequest(conn_info, LoggerLevel::ERROR,
                            "Failed to cancel HTTP/2 extended CONNECT preparation for "
                            "stream=%d on %y: %s", dispatch_stream_id, dispatch_uh,
                            log_get_masked_exception_summary(cancel_ex));
                    }
                }
                # Send error for this stream only — other streams continue
                try {
                    dispatch_sock.submitHttp2Response(dispatch_stream_id, 503,
                        {"content-type": "text/plain"},
                        "Service Unavailable");
                } catch () {}
                wakeSocketIfPresent(dispatch_sock, dispatch_uh,
                    "HTTP/2 extended CONNECT submit failure response", conn_info);
                cleanup_stream();
            });
        }
    }

    #! Refuses an HTTP/2 request whose async target was deleted before its response (qore#8091)
    /** A deleted object is no value for its class type (qore#7760): a target that was deleted after the request was
        read (by another thread, or by its own code), in its preparation, before or after its task took it, cannot
        answer the request.  As for an HTTP/3 request (see Priv::DeletedTargetRefusal, qore#8016), the request is
        answered with 503 (Service Unavailable), which ends its stream, and is logged; the connection's other streams
        go on: the connection's entry takes a target that refuses their requests in the place of the deleted one
        (Priv::DeletedTargetRefusal), as an entry with a deleted target cannot be read for the connection's next
        request or for the resume of its reading (qore#8116).  The listener's accepts are stopped by its next
        accept, which takes the deleted target (qore#8011).  A method of its own, so that its code is out of the path
        of every request; its own code raises no exception

        @param uh the connection's key
        @param sock the connection's socket
        @param stream_id the request's stream
        @param log_context the object with the log value of the request, if any
        @param cleanup_stream the release of the session's record of the stream, if it is released here
    */
    private:internal refuseHttp2RequestOfDeletedTarget(string uh, Socket sock, int stream_id, auto log_context,
            *code<nothing()> cleanup_stream) {
        # first, so that the connection's next requests are refused
        startRefusalOfDeletedTarget(uh, stream_id, log_context);
        try {
            sock.submitHttp2Response(stream_id, 503, {"content-type": "text/plain"}, "Service Unavailable");
        } catch () {
        }
        try {
            wakeSocketIfPresent(sock, uh, "HTTP/2 refusal of a deleted target", log_context);
        } catch () {
        }
        if (cleanup_stream) {
            try {
                cleanup_stream();
            } catch () {
            }
        }
    }

    #! Replaces the deleted async target of a connection's entry with one that refuses its requests (qore#8116)
    /** A deleted object is no value for its class type (qore#7760): an entry with a deleted target cannot be copied to
        its type, which the resume of the connection's reading and the dispatch of its next request do, so that the
        connection hung.  The lock is taken; an entry that is gone, or whose target exists, is not changed

        @param uh the connection's key
    */
    private:internal replaceDeletedTargetOfConnection(string uh) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        AutoWriteLock al(m_pin);
        if (connections{uh} && !connections{uh}.target) {
            connections{uh}.target = new Priv::DeletedTargetRefusal(self);
        }
    }

    #! Replaces a target that is destroyed in the entries of this controller's connections with one that refuses their
    #! requests (qore#8116); called by the target's destructor (see Priv::HttpTargetRegistry)
    /** A deleted object is no value for its class type (qore#7760): a completion that assigns the target of an entry
        that holds a deleted target raises an exception, so that an HTTP/1.1 or HTTP/2 connection whose target was
        deleted outside the refusal of a request (between two requests, or by a handler that returns a result) got no
        response to its next request, and its client waited for its timeout.  The target replaces itself while it is
        destroyed, before it is deleted, so that a request makes no test of its target.  The entries of the listeners
        are not changed: a listener whose target was deleted accepts no new connections (see handleAcceptResult()),
        and the entries of an HTTP/3 listener's requests, which a request tests its listener's target for, are not
        changed either (see handleHttp3Request(), qore#8016).

        The lock is not taken again by a thread that holds it for writing (an entry released under the lock was the last
        reference to the target, so that no entry holds it), and a thread that holds it for reading, which cannot
        change the entries, leaves them as they are (the refusals of the requests whose target was deleted replace it
        then, see replaceDeletedTargetOfConnection())

        @param target the target that is destroyed
    */
    private:internal replaceDestroyedTarget(HttpAsyncTarget target) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (m_pin.writeLockOwner()) {
            replaceDestroyedTargetIntern(target);
            return;
        }
        if (m_pin.readLockOwner()) {
            return;
        }
        AutoWriteLock al(m_pin);
        replaceDestroyedTargetIntern(target);
    }

    #! Replaces a target that is destroyed in the entries of this controller; the lock is held for writing
    private:internal replaceDestroyedTargetIntern(HttpAsyncTarget target) {
        int conns = 0;
        foreach string uh in (keys connections) {
            if (connections{uh}.target == target && connections{uh}.state != HttpConnectionState::Http3
                    && connections{uh}.state != HttpConnectionState::Http3Sending) {
                connections{uh}.target = destroyed_target_refusal
                    ?? (destroyed_target_refusal = new Priv::DeletedTargetRefusal(self));
                ++conns;
            }
        }
        if (conns) {
            logIntern(LoggerLevel::ERROR, "the async target of %d connection%s was deleted: %s requests are "
                "refused", conns, conns == 1 ? "" : "s", conns == 1 ? "its" : "their");
        }
    }

    #! Starts the refusal of an HTTP/2 request whose async target was deleted: logs it (qore#8091), and replaces the
    #! connection's deleted target (see replaceDeletedTargetOfConnection(), qore#8116); raises no exception
    /** Called before the connection's reading is resumed, so that the resume, and the connection's next requests, find
        a target that refuses them
    */
    private:internal startRefusalOfDeletedTarget(string uh, int stream_id, auto log_context) {
        logRequest(log_context, LoggerLevel::ERROR,
            "the async target of HTTP/2 stream %d on %y was deleted: the request is refused", stream_id, uh);
        try {
            replaceDeletedTargetOfConnection(uh);
        } catch () {
        }
    }

    #! Handles the result of an HTTP/2 request in multiplexing mode
    /** Called on a handler_pool worker thread.  h2op remains on the I/O thread
        reading frames.  Responses are sent via separate send operations submitted
        to the I/O controller, allowing multiple concurrent requests per connection.

        Supports all response types:
        - Regular responses (with or without body)
        - InputStream responses (read on handler thread, submitted to nghttp2)
        - Streaming responses (SSE, WebSocket) via dedicated handlers

        The answer is also sent if the thread was canceled after the handler returned it

        A body that the I/O thread may not read is read on a thread of its own, which then gives the place of the
        request back

        @param place the place of the request, if it has one that the caller has not given back
    */
    private handleHttp2MultiplexedResult(string uh, hash<HttpActiveConnectionInfo> cinfo,
            int stream_id, hash<HttpRequestResultInfo> result, *Priv::HttpRequestPlace place) {
        defer_thread_cancel(\sendHttp2MultiplexedResult(), uh, cinfo, stream_id, result, place);
    }

    #! Implements handleHttp2MultiplexedResult(), which defers the cancellation of the thread
    private:internal sendHttp2MultiplexedResult(string uh, hash<HttpActiveConnectionInfo> cinfo,
            int stream_id, hash<HttpRequestResultInfo> result, *Priv::HttpRequestPlace place) {
        timeout response_delay = result.response_delay ?? 0ms;
        remove result.response_delay;
        if (response_delay > 0ms && responseRequiresHandlerThread(result)) {
            logRequest(cinfo, LoggerLevel::WARN, "ignoring response_delay=%y for HTTP/2 stream=%d "
                "on %y: streaming/blocking responses cannot be paced on the dispatcher "
                "pool", response_delay, stream_id, uh);
            response_delay = 0ms;
        }
        if (deferRequestResult(uh, response_delay, sub () {
                handleHttp2MultiplexedResult(uh, cinfo, stream_id, result);
            })) {
            return;
        }

        if (result.close) {
            # For HTTP/2, don't close the entire connection — HTTP/2 is multiplexed,
            # so closing the connection would kill all active streams.  Instead, send
            # the error response on this stream and let the connection continue.
            logRequest(cinfo, LoggerLevel::DEBUG, "HTTP/2 handler requested close for stream %d on %y "
                "(stream-only; connection stays open)", stream_id, uh);
            if (result.code) {
                try {
                    cinfo.sock.submitHttp2Response(stream_id, result.code, result.hdr,
                        result.body);
                } catch (hash<ExceptionInfo> ex) {
                    logRequest(cinfo, LoggerLevel::DEBUG, "HTTP/2 close response stream=%d failed: %s",
                        stream_id, log_get_masked_exception_summary(ex));
                }
            }
            controller.wakeSocket(cinfo.sock);
            return;
        }

        if (result.dedicated) {
            # Connection was handed to a dedicated handler (WebSocket/SSE).
            # The handler manages the stream directly via sendStreamData() /
            # submitConnectResponse() etc.  h2op is still on the I/O thread
            # handling other streams, so do NOT remove the connection or close.
            logRequest(cinfo, LoggerLevel::DEBUG,
                "HTTP/2 stream %d on %y handed to dedicated handler", stream_id, uh);
            controller.wakeSocket(cinfo.sock);
            return;
        }

        # Submit HTTP/2 response directly to the nghttp2 session.
        # The read operation (h2op) on the I/O thread handles the actual socket write
        # via sendPendingData() in its continuePoll().  This avoids creating a separate
        # send operation which would conflict with h2op's non-blocking mode management.
        if (result.code && !result.streaming) {
            try {
                # Convert send_callback to InputStream for HTTP/2 (send_callback is
                # HTTP/1.x chunked-only; HTTP/2 uses DATA frames via InputStream)
                if (result.send_callback && !result.input_stream) {
                    auto cb = result.send_callback;
                    result.input_stream = new HttpServer::CallbackInputStream(
                        auto sub() { return cb(); }, cinfo.sock);
                    remove result.send_callback;
                    remove result.hdr."Transfer-Encoding";
                }

                # InputStream response body: try the fast path; if the
                # C++ gate rejects (non-I/O-thread-safe), spawn a producer.
                # See the H3 branch above for detail on why the gate
                # (not the Qore-level isIoThreadSafe()) is authoritative.
                if (result.input_stream) {
                    hash<auto> resp_hdr = result.hdr ?? {};
                    remove resp_hdr."Transfer-Encoding";
                    # the bounds of a body that the I/O thread sends, for the connection (qore#7280)
                    hash<auto> send_settings = getStreamSendSettings(cinfo.listener);
                    cinfo.sock.setHttp2InputStreamSendBound(send_settings.stream_send_min_rate,
                        send_settings.stream_send_min_rate_window, HttpServer::StreamStallTimeout);
                    int rv = cinfo.sock.submitHttp2StreamingResponseWithStream(
                        stream_id, result.code, resp_hdr, result.input_stream);
                    if (!rv) {
                        # Memory-backed stream — I/O thread drives it.
                        logRequest(cinfo, LoggerLevel::DEBUG, "HTTP/2 stream %d: submitting "
                            "InputStream response (CL=%y)",
                            stream_id, result.hdr."Content-Length");
                        controller.wakeSocket(cinfo.sock);
                        return;
                    }
                    # C++ gate rejected: spawn a producer worker.
                    cinfo.sock.submitHttp2StreamingResponseHeaders(stream_id,
                        result.code, resp_hdr);
                    result.input_stream.unassignThread();
                    code<nothing()> wake_fn = sub () {
                        controller.wakeSocket(cinfo.sock);
                    };
                    HttpServer::StreamResponseProducer producer(cinfo.sock,
                        stream_id, NOTHING, result.input_stream, wake_fn,
                        HttpServer::StreamSendBound::forHeaderInfo(HttpServer::StreamStallTimeout,
                            getStreamSendSettings(cinfo.listener)));
                    startProducer(producer, place);
                    controller.wakeSocket(cinfo.sock);
                    return;
                }

                # In-memory response body
                *data body = result.body;

                # Submit response to nghttp2 session (thread-safe)
                cinfo.sock.submitHttp2Response(stream_id, result.code, result.hdr, body);

                # Wake the I/O controller so the H2 poll operation can flush
                # the response frames non-blockingly via continuePoll() → sendPendingData(0).
                #
                # We must NOT call flushHttp2(-1) here — that does a blocking
                # send (sendPendingDataBlocking) while holding Http2Session::m.
                # If the socket is non-blocking (set by the I/O controller) and
                # the send buffer is full, sendIntern blocks in poll(-1) while
                # holding the mutex.  The I/O thread needs that same mutex to
                # process incoming ACKs that would unblock the send — deadlock.
                # NOTE: h2op was already resumed by this request's dispatch path before
                # handleHttp2MultiplexedResult() ran; do NOT call resumeMultiplexedReading()
                # after submitHttp2Response(), or this worker can steal a subsequent
                # body_streaming request's REQUEST_READY pause before register_body_queue()
                # enables stream flow-control backpressure (qore#5859, qore#9399).
                controller.wakeSocket(cinfo.sock);
            } catch (hash<ExceptionInfo> ex) {
                # Submitting a response onto a connection that has already gone away
                # (client disconnect, server shutdown) is a routine race, not a server
                # fault: the HTTP/2 session is torn down with the socket, so
                # submitHttp2Response() reports "no HTTP/2 session active".  Reporting
                # that at ERROR drowns out genuine failures, and there is no peer left
                # to send RST_STREAM to either.
                bool connection_gone = True;
                try {
                    connection_gone = !cinfo.sock.isOpen();
                } catch (hash<ExceptionInfo> ex2) {
                }
                # the handler submitted the response on its stream itself (ex: with a poll operation): the stream is
                # left to it (qoretechnologies/qore#7212)
                if (ex.desc =~ /^response already submitted/) {
                    logRequest(cinfo, LoggerLevel::DEBUG,
                        "HTTP/2 stream=%d on %y: the handler submitted the response",
                        stream_id, uh);
                    # as after a response that the controller submits
                    try {
                        controller.wakeSocket(cinfo.sock);
                    } catch () {}
                    return;
                }
                logRequest(cinfo, connection_gone ? LoggerLevel::DEBUG : LoggerLevel::ERROR,
                    "Error submitting HTTP/2 response for stream=%d on %y: %s",
                    stream_id, uh, log_get_masked_exception_summary(ex));
                if (!connection_gone) {
                    # a response that is refused before anything is sent (such as a content-length that does not
                    # match its body) is answered with an error (qoretechnologies/qore#7212); otherwise RST_STREAM is
                    # sent, so the client gets an error instead of waiting forever
                    try {
                        cinfo.sock.submitHttp2Response(stream_id, 500, {"Content-Type": "text/plain"},
                            HttpServer::HttpCodes{500});
                        controller.wakeSocket(cinfo.sock);
                    } catch (hash<ExceptionInfo> ex2) {
                        # a stream that has a response already, which the handler submitted itself, is left to it
                        if (ex2.desc !~ /^response already submitted/) {
                            try {
                                cinfo.sock.resetHttp2Stream(stream_id);
                                controller.wakeSocket(cinfo.sock);
                            } catch () {}
                        }
                    }
                }
            }
            return;
        }

        # Streaming responses: the handler has set up a streaming operation
        # (SSE or WebSocket) that manages the stream directly.  The dedicated
        # handler sends data via sendStreamData() / submitConnectResponse() etc.
        # h2op continues on the I/O thread handling other streams.
        if (result.streaming) {
            logRequest(cinfo, LoggerLevel::DEBUG,
                "HTTP/2 streaming response for stream=%d on %y (type=%y)",
                stream_id, uh, result.stream_type);
            # The streaming handler manages the stream lifecycle directly.
            # h2op stays on the I/O thread reading other streams.
            # Wake the I/O controller in case the handler already queued data.
            controller.wakeSocket(cinfo.sock);
            return;
        }

        # No response code — the handler already managed the response lifecycle
        # (e.g., persistent handler loop completed, WebSocket/SSE upgrade consumed the
        # response).  Just wake the controller and return; do NOT send a spurious 500
        # on the already-completed stream, which would corrupt the HTTP/2 session.
        if (!result.code) {
            logRequest(cinfo, LoggerLevel::DEBUG,
                "HTTP/2 stream %d on %y: handler already sent response "
                "(no code in result)", stream_id, uh);
            controller.wakeSocket(cinfo.sock);
            return;
        }

        # Fallback: code is set but streaming is also set without a stream type
        # This shouldn't happen but handle it gracefully
        try {
            cinfo.sock.submitHttp2Response(stream_id, result.code, result.hdr, result.body);
            controller.wakeSocket(cinfo.sock);
        } catch (hash<ExceptionInfo> ex) {
            logRequest(cinfo, LoggerLevel::ERROR,
                "Error submitting HTTP/2 fallback response for stream=%d on %y: %s",
                stream_id, uh, log_get_masked_exception_summary(ex));
        }
    }

    #! The number of closed connections kept for getRecentConnectionCloses()
    const RecentCloseMax = 16;

    #! Returns the HTTP/2 and HTTP/3 connections closed most recently, oldest first, with why (qore#7443)
    /** For diagnostics: the reason is where and why the server's operation closed the connection.

        @return a list of hashes with the keys \c connection (the connection's key), \c protocol (\c "h2" or
        \c "h3"), \c reason, \c err and \c desc (the error, if any) and \c closed (when); at most the last 16
    */
    list<hash<auto>> getRecentConnectionCloses() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex rcl_pin = recent_closes_lock;
        AutoLock al(rcl_pin);
        return recent_closes;
    }

    #! Records why a connection was closed (see getRecentConnectionCloses()); only called when it is closed
    private recordConnectionClose(string uh, string protocol, string reason, *hash<auto> error) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex rcl_pin = recent_closes_lock;
        hash<auto> entry = {
            "connection": uh,
            "protocol": protocol,
            "reason": reason,
            "err": error.err,
            "desc": error.desc,
            "closed": now_us(),
        };
        AutoLock al(rcl_pin);
        push recent_closes, entry;
        if (recent_closes.size() > RecentCloseMax) {
            splice recent_closes, 0, 1;
        }
    }

    #! Handles HTTP/2 connection closed
    private handleHttp2ConnectionClosed(string uh, hash<HttpActiveConnectionInfo> cinfo,
            Http2PollOperation h2op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        # the end of the connection, also if code that runs here (the target's error handler, the log or a listener)
        # cancels the thread, which then gets no lock without the deferral; the last of these runs first
        on_exit defer_thread_cancel(sub () {
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
                # each stream is removed when its end is reported: this is for a stream whose end is not, as this
                # thread was cancelled before
                remove sse_streams{uh};
            }

            # Cancel the poll operation from the I/O controller cache to release socket reference
            try {
                controller.cancel(cinfo.sock);
            } catch (hash<ExceptionInfo> ex) {
                logIntern(LoggerLevel::DEBUG, "Error cancelling HTTP/2 operation for %y: %s", uh,
                    log_get_masked_exception_summary(ex));
            }
        });
        # Notify all registered stream listeners (e.g., WebSocketStreamProcessor)
        # that the connection is dead. Without this, handler threads block forever
        # in stream_done.waitForZero() because no onStreamData() fires for a
        # closed connection.
        on_exit notifyStreamsClosed(h2op);
        on_exit defer_thread_cancel(sub () { signalPersistentQueuesForConnection(uh); });

        *hash<auto> error = h2op.getError();
        # where and why the operation closed the connection (qore#7443)
        string reason = h2op.getCloseReason() ?? "no reason recorded";
        recordConnectionClose(uh, "h2", reason, error);
        if (error) {
            logIntern(LoggerLevel::DEBUG, "HTTP/2 connection closed with error: %y (%s): %s",
                uh, log_get_masked_exception_summary(error), reason);
            dispatchOnError(cinfo.target, cinfo.sock, cast<hash<ExceptionInfo>>(error),
                cinfo.listener, cinfo.cx, uh, "HTTP/2 connection close");
        } else {
            logIntern(LoggerLevel::DEBUG, "HTTP/2 connection closed: %y: %s", uh, reason);
        }
    }

    #! Notifies the stream listeners of a connection that has ended, also if the code of one cancels the thread
    /** The listeners run user code (the messages of a WebSocket that arrived before the end, for example); a thread
        that this code cancels gets no lock any more, so that the listeners that follow learn nothing of the end.  All
        are then notified again on a thread of its own, which does nothing for a stream that has ended already.

        @param op the connection's operation: a @ref Http2PollOperation or an Http3ServerPollOperation
        @param before the number of listeners when the thread before this one started; a thread whose listeners ended
        no stream is not followed by another one, so that a listener that always cancels its thread starts no endless
        chain
    */
    private:internal notifyStreamsClosed(object op, *int before) {
        code<int()> listeners = int sub () {
            return defer_thread_cancel(int sub () { return op.getStreamRegistrationInfo().listeners; });
        };
        # a thread that has been cancelled already runs none of this code, also not the callbacks of the watched
        # responses, which are called only once; as this thread ends no stream, it does not count for the next one
        if (!exists before && thread_cancelled()) {
            startStreamsClosed(op, listeners() + 1);
            return;
        }
        on_exit if (thread_cancelled()) {
            # not in the deferral: the listeners run in this thread if no other one can be started
            int left = listeners();
            if (left && (!exists before || left < before)) {
                startStreamsClosed(op, left);
            }
        }
        op.notifyStreamListenersClosed();
    }

    #! Calls @ref notifyStreamsClosed() on a thread of its own; see @ref runOnThreadOfItsOwn()
    private:internal startStreamsClosed(object op, *int before) {
        runOnThreadOfItsOwn(HttpAsyncSocketIoController::getStreamsClosedCall(self, op, before));
    }

    #! Returns a call that notifies stream listeners of an ended operation without holding a strong reference to the
    #! controller (qore#10250)
    private:internal static code<nothing()> getStreamsClosedCall(HttpAsyncSocketIoController ctrl, object op,
            *int before) {
        HttpAsyncSocketIoController weak_ctrl := ctrl;
        return sub () {
            if (Option::HAVE_LIBRARY_DEBUGGING) {
                *code<nothing()> hook = dbg_streams_closed_hook;
                if (hook) {
                    try {
                        hook();
                    } catch (hash<ExceptionInfo> ex) {
                    }
                }
            }
            try {
                *HttpAsyncSocketIoController c = weak_ctrl;
                if (c) {
                    c.notifyStreamsClosed(op, before);
                } else {
                    op.notifyStreamListenersClosed();
                }
            } catch (hash<ExceptionInfo> ex) {
                # the controller may be gone by the time this thread runs
                try {
                    *HttpAsyncSocketIoController c = weak_ctrl;
                    if (c) {
                        c.logIntern(LoggerLevel::DEBUG, "error notifying the streams of an ended HTTP/2 connection or "
                            "HTTP/3 listener: %s", log_get_masked_exception_summary(ex));
                    }
                } catch () {
                }
            }
        };
    }

    #! Handles HTTP/2 async send completion (called on I/O thread)
    /** After the I/O thread drives h2op through SENDING -> SENT, this method
        handles the keep-alive/close transition — the same logic that was
        previously done synchronously on the handler thread.
    */
    private handleHttp2SendComplete(string uh, hash<HttpActiveConnectionInfo> cinfo,
            Http2PollOperation h2op) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        RWLock m_pin = m;
        if (h2op.shouldKeepAlive()) {
            logIntern(LoggerLevel::DEBUG, "HTTP/2 async send complete, waiting for next request: %y", uh);
            h2op.startReadNextRequest();
            hash<HttpActiveConnectionInfo> new_cinfo;
            {
                AutoWriteLock al(m_pin);
                # Check if connection still exists
                if (!connections.hasKey(uh)) {
                    try { cinfo.sock.close(); } catch () {}
                    return;
                }
                # Cast to typed hash to update fields and assign back
                hash<HttpActiveConnectionInfo> conn_info = cast<hash<HttpActiveConnectionInfo>>(connections{uh});
                conn_info.stream_op = h2op;
                conn_info.state = HttpConnectionState::Http2;
                new_cinfo = putConnUnlocked(uh, conn_info);
            }
            submitConnectionOp(uh, new_cinfo);
        } else {
            logIntern(LoggerLevel::DEBUG, "HTTP/2 async send complete, closing: %y", uh);
            {
                AutoWriteLock al(m_pin);
                remove connections{uh};
            }
            try { cinfo.sock.close(); } catch () {}
        }
    }

    #! Calls log(), which a subclass can reimplement, for the controller's own messages; an error is not propagated
    /** The controller logs its messages only through this method, so that a logging failure, also one of a subclass
        that reimplements log(), never cuts off a request, a stop, an add or a cleanup (qore#8731); the error is
        dropped, and printed on standard error with debugging enabled (@ref enable-debug "%enable-debug")
    */
    private:internal logIntern(int level, string fmt, ...) {
        # the controller's own log(): its implementation is called as it is, with no argument list, so that a
        # message that the logger does not enable costs one level check, as a direct call of log() did
        if (own_log) {
            try {
                # most messages of a request: not logged
                if (!log_callback && !(logger && logger.isEnabledFor(level))) {
                    return;
                }
            } catch () {
                # logImpl() reports it
            }
            logImpl(level, fmt, argv);
            return;
        }
        try {
            softlist<auto> args = (level, fmt);
            if (argv) {
                args += argv;
            }
            call_function_args(\log(), args);
        } catch (hash<ExceptionInfo> ex) {
            @debug(stderr.printf("HttpAsyncSocketIoController::log(): the error is dropped: %s: %s\n",
                get_ex_pos(ex), log_get_masked_exception_summary(ex)));
        }
    }

    #! Logs a message about one request, as logIntern() does
    /** @param log_context the object with the log value of the request, which the log callback gets (see
        setLogCallback()), or the information of the request's connection, whose context has the object: it is looked up
        only for a message that the callback gets; any other value is ignored, as a context can come from the
        application
    */
    private:internal logRequest(auto log_context, int level, string fmt, ...) {
        if (own_log) {
            try {
                # as in logIntern()
                if (!log_callback && !(logger && logger.isEnabledFor(level))) {
                    return;
                }
            } catch () {
                # logImpl() reports it
            }
            logImpl(level, fmt, argv, log_context);
            return;
        }
        # log() gets the message as any other
        softlist<auto> args = (level, fmt);
        if (argv) {
            args += argv;
        }
        call_function_args(\logIntern(), args);
    }

    #! Returns the context of a new request, with an object for its log value if there is a log callback
    /** @param cx the context of the connection or of the request; the object of an earlier request of the same
        connection is not kept
    */
    private:internal hash<auto> getRequestContext(hash<auto> cx) {
        if (log_callback) {
            cx."log-context" = new HttpRequestLogContext(log_context_key);
        } else if (cx.hasKey("log-context")) {
            remove cx."log-context";
        }
        return cx;
    }

    #! Returns the object with the log value of the request that the operation of a connection belongs to, if any
    /** A connection keeps the context of its last request while the operation that sends the response also waits for
        the next request and reads its header: an error of the connection is one of the last request only until its
        response has been sent

        @param op the operation, which holds the object of its request
        @param state the state of the connection when the operation was submitted
        @param cinfo the entry of the connection, if there still is one
    */
    private:internal auto getOperationLogContext(*AbstractPollOperation op, string state,
            *hash<HttpActiveConnectionInfo> cinfo) {
        *object rv = op instanceof HttpConnectionPollOperationBase
            ? cast<HttpConnectionPollOperationBase>(op).getLogContext()
            : (op instanceof Priv::HttpResponsePollOperation
                ? cast<Priv::HttpResponsePollOperation>(op).log_context
                : NOTHING);
        if (!rv) {
            auto log_context = cinfo.cx."log-context";
            # another value under the key is the application's own
            if (!(log_context instanceof HttpRequestLogContext)) {
                return;
            }
            rv = log_context;
        }
        if (op && (state == HttpConnectionState::SendAndReadHeader
                || state == HttpConnectionState::SendStreamAndReadHeader)) {
            string op_state = op.getState();
            if (op_state != "sending" && op_state != "sending-headers" && op_state != "streaming-body"
                && op_state != "send-error") {
                return;
            }
        }
        return rv;
    }

    #! Returns @ref True "True" if a message of the given level is written
    /** @param cbi the log callback with its level, if any (see setLogCallback())
    */
    private:internal bool isLogEnabled(int level, *hash<auto> cbi) {
        return HttpAsyncSocketIoController::isLevelEnabled(level, logger, cbi);
    }

    #! Returns @ref True "True" if a message of the given level is written to the given logger or callback
    private:internal static bool isLevelEnabled(int level, *LoggerInterface logger, *hash<auto> cbi) {
        if (cbi && exists cbi.level) {
            return level >= cbi.level;
        }
        return logger ? logger.isEnabledFor(level) : cbi.toBool();
    }

    #! Logs a message; an exception of the logger is not propagated
    /** A logging failure never interrupts the controller's logic: the logger is the application's, and an exception
        that it raises (an appender that fails, for example) would otherwise cut off the step that logs, such as a stop,
        a drain, or the close of a connection, part-way through, leaving connections registered and open, sessions not
        told to close, and drains that wait for their timeout.  The exception is dropped, as in
        HttpListener::log() of the HttpServer module (qore#8731); with debugging enabled
        (@ref enable-debug "%enable-debug"), it is printed on standard error, so that an error of a message of this
        module (a wrong format, for example) stays visible.
    */
    private log(int level, string fmt) {
        logImpl(level, fmt, argv);
    }

    #! The implementation of log() of this class; an exception of the logger is not propagated (see log())
    /** logIntern() calls it directly for an object whose log() is this class's (see own_log)
    */
    private:internal logImpl(int level, string fmt, *list<auto> args, auto log_context) {
        try {
            # read once: another thread can change it
            *hash<auto> cbi = log_callback;
            if (cbi) {
                if (isLogEnabled(level, cbi)) {
                    if (log_context.typeCode() == NT_HASH) {
                        log_context = log_context.cx."log-context";
                    }
                    cbi.cb(level, vsprintf(fmt, args),
                        log_context instanceof HttpRequestLogContext
                            ? cast<HttpRequestLogContext>(log_context).getValueForOwner(log_context_key)
                            : NOTHING);
                }
                return;
            }
            # the message is formatted only if it is logged: this is called several times for every request
            if (logger && logger.isEnabledFor(level)) {
                # use "%s" wrapper so the already-formatted message is treated as a
                # literal — re-passing it as Logger::log()'s format string would
                # re-interpret any embedded "%XY" (e.g. URL-encoded "%2F") and
                # collapse pure "%s" results to empty output
                logger.log(level, "%s", vsprintf(fmt, args));
            }
        } catch (hash<ExceptionInfo> ex) {
            # a logging failure is not the controller's (see above); debug runs show it
            @debug(stderr.printf("HttpAsyncSocketIoController::log(): the error of the logger is dropped: %s: %s\n",
                get_ex_pos(ex), log_get_masked_exception_summary(ex)));
        }
    }

    #! Returns True if protocol diagnostics are enabled, so that a value of a request is masked for a message
    /** The values are arguments of a call of log(), and are evaluated before it, outside of the handling of log(): an
        exception of the logger (an isEnabledFor() that raises) is dropped here, as in log(), so that it does not cut
        off the handling of the request whose message is logged, such as its routing to a persistent queue
        (qore#8731); the value is then not given
    */
    private bool isRequestLogged() {
        try {
            # for every request: without a callback only the check of the logger
            *hash<auto> cbi = log_callback;
            return cbi ? isLogEnabled(LoggerLevel::DEBUG, cbi)
                : (logger && logger.isEnabledFor(LoggerLevel::DEBUG)).toBool();
        } catch (hash<ExceptionInfo> ex) {
            # a logging failure is not the controller's (see log()); debug runs show it
            @debug(stderr.printf("HttpAsyncSocketIoController::isRequestLogged(): the error of the logger is "
                "dropped: %s: %s\n", get_ex_pos(ex), log_get_masked_exception_summary(ex)));
            return False;
        }
    }

    #! Returns a safe request target only when protocol diagnostics are enabled
    private string getLogRequestPath(string path) {
        # the target is also masked as a log message, as the request line of the server is: the values of sensitive
        # names stay masked in every query log masking mode (qore#9192)
        return isRequestLogged() ? http_mask_data(query_log_mask.maskTarget(path)) : "";
    }

    #! Returns the method and the safe target of a request only when protocol diagnostics are enabled
    /** The method of an HTTP/1.x request is everything before the first space, so it can be any text
    */
    private string getLogRequestLine(auto method, string path) {
        return isRequestLogged()
            ? sprintf("%s %s", http_get_masked_excerpt(method), http_mask_data(query_log_mask.maskTarget(path)))
            : "";
    }

    #! Returns the value of a field of a request, masked, only when protocol diagnostics are enabled
    private auto getLogRequestField(auto value) {
        return isRequestLogged() ? http_get_masked_excerpt(value) : NOTHING;
    }

    #! Returns the effective HTTP version respecting global HTTP/2 mode
    private string getEffectiveHttpVersion(string configured_version) {
        string global_mode = get_global_http2_mode();
        if (global_mode == "disabled"
            && (configured_version == HttpVersionMode::Auto
                || configured_version == HttpVersionMode::Http20
                || configured_version == "2")) {
            return HttpVersionMode::Http11;
        }
        return configured_version;
    }
}

} # namespace HttpServerAsyncIo

#! @cond nodoc
namespace Priv {
#! The pool stays until the last worker of that generation returns.
/** The controller submits tasks to it (HttpAsyncSocketIoController::submitHandlerTask()); a task has its handoff as
    its cancel data: an HttpHandlerHandoff for an HTTP/1.1 dispatch (see cancelTask()), an HttpTaskHandoff for a task
    of HttpAsyncSocketIoController::submitToHandlerPool() (see taskError())
*/
class HttpHandlerPool inherits ThreadPool {
    public {
        Counter active();
    }

    constructor(hash<auto> opts) : ThreadPool(opts.max_handler_threads ?? 0,
            opts.min_idle_handler_threads ?? 0, opts.max_idle_handler_threads ?? 0) {
        # set once for the pool, so that a task costs nothing more (qore#7784, qore#8116); neither callback refers to
        # the controller, which the pool can outlive, or keeps the pool alive
        setTaskCancelCallback(\HttpHandlerPool::cancelTask());
        setTaskErrorCallback(HttpHandlerPool::getTaskErrorCallback(self));
    }

    #! Returns the pool's task error callback, which gives the pool to taskError()
    /** Static, and with a weak reference, so that the callback does not keep the pool alive, which holds it
    */
    private:internal static code<*bool(code, auto, hash<ExceptionInfo>)> getTaskErrorCallback(HttpHandlerPool pool) {
        HttpHandlerPool weak_pool := pool;
        return *bool sub (code task, auto cancel_data, hash<ExceptionInfo> ex) {
            # no value if the pool was deleted
            return HttpHandlerPool::taskError(weak_pool, task, cancel_data, ex);
        };
    }

    #! Makes this thread count as one that runs a task of the pool, for a worker that ends the work of a task that did
    #! not run it: installs the pool's identity and takes its active count
    /** @param pool the pool, or @ref nothing for none

        @return the count, which the caller gives back if it is still \c handler_task_count; none without a pool, also
        for one that a task of its own deletes meanwhile: its stop does not wait for its workers
    */
    static *Counter enterEndedTask(*HttpHandlerPool pool) {
        *Counter count;
        try {
            count = pool.active;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "OBJECT-ALREADY-DELETED") {
                rethrow;
            }
        }
        if (count) {
            running_handler_pool = pool;
            count.inc();
            handler_task_count = count;
        }
        return count;
    }

    #! Called by the pool for each task that it cancels (qore#7784)
    /** The pool cancels the tasks that are still queued when it is stopped with ThreadPool::stop() or deleted (also
        when it outlived the controller: the controller was stopped in a task of its own pool and the thread that
        stops the pool could not be started).  The task of an HTTP/1.1 dispatch has its handoff as its cancel data:
        its dispatch ends without its request (HttpHandlerHandoff::abortDispatch()).  A task of
        HttpAsyncSocketIoController::submitToHandlerPool() has its handoff (an HttpTaskHandoff) as its cancel data:
        its work item is ended as for a task whose controller was deleted (HttpTaskHandoff::runAborted(),
        qore#7011), as its kind says (HttpHandlerTaskKind): ordinary work is dropped (qore#8088), code that must run
        once runs, and the body of an HTTP/2 or HTTP/3 request ends the request without running its handler (see
        HttpAsyncSocketIoController::abortMultiplexedRequest()). No task is called: a task that a subclass of the
        controller submitted itself, with no handoff, is released with nothing done, as by a pool without the
        callback. This runs in the pool's own thread after the pool has stopped, which can be after the controller was
        deleted, with the context of the task's submission (its sandbox scope, run-time parse options and caller
        Program), as the task would have run; see @ref Qore::Thread::ThreadPool::setTaskCancelCallback()
        "ThreadPool::setTaskCancelCallback()"

        @param task the callable of the canceled task
        @param cancel_data the task's cancel data: the handoff of an HTTP/1.1 dispatch or of a task of
        HttpAsyncSocketIoController::submitToHandlerPool()
    */
    static cancelTask(code task, auto cancel_data) {
        if (cancel_data instanceof HttpTaskHandoff) {
            cast<HttpTaskHandoff>(cancel_data).runAborted();
            return;
        }
        if (cancel_data instanceof HttpHandlerHandoff) {
            cast<HttpHandlerHandoff>(cancel_data).abortDispatch();
        }
    }

    #! Called by the pool, in the worker that ran it, for each task that raises an exception (qore#8116)
    /** A task of HttpAsyncSocketIoController::submitToHandlerPool() has its HttpTaskHandoff as its cancel data: one
        whose target's dispatch context could not be saved has left its work item in it (see
        HttpTaskHandoff::runForTaskError()).  If the target was deleted after the task tested it and before its
        dispatch context was saved (by another thread), the body runs, as for a task that finds its target deleted,
        so that an HTTP/2 or HTTP/3 request is refused (503, Service Unavailable), and the exception, which is no
        error of the task, is handled (qore#8116).  If the target exists, the work item is ended as its kind says,
        without the dispatch context (qore#7011): code that must run once runs, the body of a request cancels the
        request's preparation, and ordinary work is dropped; the exception is reported then.

        A task whose runner was never called (the pool's worker could not run the task) still has its work item too:
        that of an HTTP/1.1 dispatch ends without its request (HttpHandlerHandoff::abortRefusedDispatch()), so that a
        stop does not wait for its count, and that of a task of HttpAsyncSocketIoController::submitToHandlerPool() is
        ended as for a task whose controller was deleted (HttpTaskHandoff::runAborted()); the exception is reported.
        This thread is a worker of the pool: the work ends with the pool's identity and active count, as in a task, as
        it can stop the controller (the target's cancelPreparedHttpRequest() or code that must run once).

        The exceptions of other tasks are reported as by a pool without the callback.  Called only when a task raises
        an exception, so that a task that runs costs nothing more; see
        @ref Qore::Thread::ThreadPool::setTaskErrorCallback() "ThreadPool::setTaskErrorCallback()"

        @param pool the pool, or @ref nothing if it was deleted
        @param task the callable of the task
        @param cancel_data the task's cancel data: its handoff
        @param ex the task's exception

        @return @ref True if the exception was handled
    */
    static *bool taskError(*HttpHandlerPool pool, code task, auto cancel_data, hash<ExceptionInfo> ex) {
        if (cancel_data instanceof HttpTaskHandoff) {
            return cast<HttpTaskHandoff>(cancel_data).runForTaskError(pool);
        }
        if (cancel_data instanceof HttpHandlerHandoff) {
            # does nothing if the task's runner was called: the run or the runner ended the dispatch then
            cast<HttpHandlerHandoff>(cancel_data).abortRefusedDispatch(pool);
        }
    }
}

#! The requests that wait for a thread of the handler pool, if the pool has a maximum number of threads
/** A request takes a place before its target prepares it, and gives it back when a thread has it, or when its client is
    gone.  The task of such a request stays in the pool's queue until a thread skips it, so the entries of the queue
    have a limit of their own: a client that starts requests and resets them again and again cannot fill the queue.
*/
class HttpWaitingRequests {
    public {
        #! the default limit for each thread of the pool, and the least default
        const PerThread = 16;
        const MinDefault = 1024;

        #! the entries of the pool's queue for each request that can wait
        const EntryFactor = 4;

        #! the least time between two log messages about refused requests, in milliseconds
        const LogInterval = 60000;
    }

    private:internal {
        Mutex lck();
        int max_waiting;
        int waiting = 0;
        int entries = 0;
        int refused = 0;
        #! the time of the last log message
        *int logged;
    }

    #! Creates the object
    /** @param threads the maximum number of threads of the pool
        @param limit the most requests that wait; none for the default
    */
    constructor(int threads, *int limit) {
        max_waiting = limit ?? max(MinDefault, PerThread * threads);
    }

    #! Returns a place for a request, or none if too many requests wait
    *HttpWaitingRequest take() {
        {
            AutoLock al(lck);
            if (waiting >= max_waiting || entries >= max_waiting * EntryFactor) {
                ++refused;
                return;
            }
            ++waiting;
            ++entries;
        }
        return new HttpWaitingRequest(self);
    }

    #! Gives back a place
    /** @param request the request does not wait any more
        @param entry the task has left the queue
    */
    release(bool request, bool entry) {
        AutoLock al(lck);
        if (request) {
            --waiting;
        }
        if (entry) {
            --entries;
        }
    }

    #! Returns the number of refused requests to log now, or 0; the first one is logged at once
    int getRefusedToLog() {
        AutoLock al(lck);
        int now = clock_get_monotonic_us() / 1000;
        if (!refused || (exists logged && now - logged < LogInterval)) {
            return 0;
        }
        logged = now;
        int rv = refused;
        refused = 0;
        return rv;
    }

    hash<HttpServerAsyncIo::HttpWaitingRequestInfo> getInfo() {
        AutoLock al(lck);
        return <HttpServerAsyncIo::HttpWaitingRequestInfo>{
            "max_waiting": max_waiting,
            "waiting": waiting,
            "queue_entries": entries,
        };
    }
}

#! The place of a request that waits for a thread of the handler pool (see HttpWaitingRequests)
/** The pool's thread and the thread that learns that the client is gone can use it at the same time */
class HttpWaitingRequest {
    private:internal {
        HttpWaitingRequests all;
        Mutex lck();
        bool waiting = True;
        bool entry = True;
    }

    constructor(HttpWaitingRequests all) {
        self.all = all;
    }

    #! Gives back what is left, also for a request that is not submitted, or whose task the pool cancels
    destructor() {
        started();
    }

    #! A thread has the task, or it is not in the queue
    /** Runs with the cancellation of the thread deferred: each lock is a cancellation point, and a place that is not
        given back is lost for the life of the controller
    */
    started() {
        defer_thread_cancel(sub () {
            bool w;
            bool e;
            {
                AutoLock al(lck);
                w = waiting;
                e = entry;
                waiting = entry = False;
            }
            if (w || e) {
                all.release(w, e);
            }
        });
    }

    #! The client is gone; the task is still in the queue
    /** Runs with the cancellation of the thread deferred, as started()
    */
    clientGone() {
        defer_thread_cancel(sub () {
            {
                AutoLock al(lck);
                if (!waiting) {
                    return;
                }
                waiting = False;
            }
            all.release(True, False);
        });
    }
}

#! The work item of one task of HttpAsyncSocketIoController::submitToHandlerPool() (qore#7494, qore#8116, qore#7011)
/** As HttpHandlerHandoff, which is the handoff of an HTTP/1.1 dispatch: a class of its own, so that the pool's task
    cancel callback, which aborts the dispatch of an HttpHandlerHandoff, ends the work item of an HttpTaskHandoff as
    its kind says (runAborted()), and so that its task error callback, which ends the work item of an HttpTaskHandoff
    whose target's dispatch context could not be saved or whose runner was never called (runForTaskError()), only ends
    a dispatch without its request (HttpHandlerHandoff::abortRefusedDispatch()).  Not a subclass, so that its creation
    costs what that of HttpHandlerHandoff does
*/
class HttpTaskHandoff {
    public {
        #! the work item, which the worker reads its target from and takes once its target's dispatch context is saved
        *hash<auto> task;
        #! the kind of the work item (qore#7011)
        HttpHandlerTaskKind kind;
        #! the active count of the worker whose save of the target's dispatch context raised an exception, which
        #! runForTaskError() ends when it has ended the work item (qore#8600)
        *Counter kept_count;
    }

    constructor(object target, code body, HttpHandlerTaskKind kind = HttpHandlerTaskKind::Ordinary) {
        task = {"target": target, "body": body};
        self.kind = kind;
    }

    #! Returns the work item and releases the handoff's reference to it; the worker calls it once
    *hash<auto> take() {
        *hash<auto> rv = remove task;
        return rv;
    }

    #! Makes a call of a method of a target that the application can delete at any time; returns False if the target
    #! was deleted, before or during the call (qore#8600)
    /** The target belongs to the application, which can delete it at any time, also in another thread between the
        check that it is a value and the call, or during the call, whose access of the deleted object then raises
        \c OBJECT-ALREADY-DELETED.  A deleted target has no dispatch context to save or restore and no preparation to
        cancel: the caller goes on without it.  Any other exception, and \c OBJECT-ALREADY-DELETED while the target is
        still a value (raised for another object), is raised.

        Every call of the restoreDispatchContext() and cancelPreparedHttpRequest() of a target is made with it, or with
        restoreContext(), which makes the restores of HttpAsyncSocketIoController::runDispatchBody(),
        HttpAsyncSocketIoController::runHandlerBody() and runAbortedItem() the same way without a closure, as they run
        at the end of every task: the cancels of HttpAsyncSocketIoController::abortMultiplexedRequest(),
        HttpAsyncSocketIoController::endOrphanedDispatch(), HttpAsyncSocketIoController::cancelPreparedRequest() and
        of an HTTP/2 or HTTP/3 request whose task could not be submitted; so is the saveDispatchContext() call of
        runAbortedItem().  The saves of a task's run are not:
        a target deleted in the save of HttpAsyncSocketIoController::runDispatchBody() is handled there, as a refused
        request (qore#8091), and the exception of the save of HttpAsyncSocketIoController::runHandlerBody() is handled
        by the pool's task error callback, which runs the body of a deleted target (runForTaskError(), qore#8116).

        @param target the target; a deleted one is no value (qore#7760)
        @param call the call of the target's method

        @return True if the call was made, False if the target was deleted before or during it
    */
    static bool callTarget(*HttpAsyncTarget target, code call) {
        if (!target) {
            return False;
        }
        try {
            call();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED" && !target) {
                return False;
            }
            rethrow;
        }
        return True;
    }

    #! Restores the dispatch context of a target that the application can delete at any time, as callTarget() calls a
    #! target's method, without a closure (qore#8600)
    /** The restore at the end of every task: a deleted target, before or during the call, has no context to restore,
        and any other exception, and \c OBJECT-ALREADY-DELETED while the target is still a value, is raised (keep in
        step with callTarget())

        @param target the target; a deleted one is no value (qore#7760)
        @param save the context that the target's saveDispatchContext() returned
    */
    static restoreContext(*HttpAsyncTarget target, auto save) {
        if (!target) {
            return;
        }
        try {
            target.restoreDispatchContext(save);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED" && !target) {
                return;
            }
            rethrow;
        }
    }

    #! Ends the work item that a task left here because its target's dispatch context could not be saved (qore#8116,
    #! qore#7011)
    /** Called by the pool's task error callback (HttpHandlerPool::taskError()) in the worker of a task that raised an
        exception.  A work item that is still here was not taken, and the task reached
        HttpAsyncSocketIoController::runHandlerPoolTask(), whose pool identity is still installed in the worker then
        (thread-local data is cleared after the task's data is released): the task's saveDispatchContext() call raised
        the exception (the work item of a task that raised an exception before, as its runner could not call the
        controller, which was deleted, was ended by its runner with runAborted(), see
        HttpAsyncSocketIoController::handlerTaskRunner()).  The work is done within the active count of the task's
        run, which the run handed over (kept_count), so that the task counts as active until its work item has ended
        (qore#8600) and the body and the target are released within it (qore#7792).

        If the target was deleted (it is no value for its class type then, qore#7760), the body runs without the
        target's dispatch context, as HttpAsyncSocketIoController::runIncompleteHandlerTask() runs it (keep in step),
        so that the body of a request answers it with the refusal of a deleted target, and the task's exception,
        whatever it is, is handled, as an HTTP/1.1 dispatch does for the failed save of a deleted target (it is no
        error of the task: the refusal is logged; qore#8116).  If the target exists, its save failed: the work item is
        ended as its kind says, without the dispatch context (runWithoutContext(), qore#7011): code that must run once
        runs, work that ends itself only ends its work, and ordinary work is dropped; the task's exception is
        reported then, and an exception of the body after it

        A work item that is here without a pool identity in the worker is that of a task whose runner was never
        called: it is ended with runAborted(), as one whose controller was deleted, and the task's exception is
        reported

        @param worker_pool the pool whose worker this is, or @ref nothing if it was deleted

        @return @ref True if the body of a work item whose target was deleted ran, so that the task's exception is
        handled
    */
    bool runForTaskError(*HttpHandlerPool worker_pool) {
        # the active count of the task's run, which the run handed over when it left the work item here (qore#8600)
        *Counter kept = remove kept_count;
        *HttpHandlerPool pool = cast<*HttpHandlerPool>(running_handler_pool);
        if (!exists task || !pool) {
            if (kept) {
                kept.dec();
            }
            # the task's runner was never called: nothing else ends the work item (it does nothing if there is none)
            if (kind == HttpHandlerTaskKind::Terminal) {
                # can be code of the application, which is interrupted as in a task
                runAborted(worker_pool);
            } else {
                # an interruption of the program must not keep the work from ending
                defer_thread_cancel(sub () { runAborted(worker_pool); });
            }
            return False;
        }
        # as HttpAsyncSocketIoController::runHandlerPoolTask(), within the run's own count, so that the task counts as
        # active until the work item has ended
        Counter count;
        if (kept) {
            count = kept;
        } else {
            count = pool.active;
            count.inc();
        }
        handler_task_count = count;
        on_exit {
            running_dispatch = NOTHING;
            if (handler_task_count) {
                handler_task_count = NOTHING;
                count.dec();
            }
        }
        # a call of its own, so that the body and the target are released when it returns, within the count
        return runTakenForTaskError();
    }

    #! Takes the work item and ends it for runForTaskError()
    private bool runTakenForTaskError() {
        *hash<auto> t = remove task;
        *code<nothing()> b = remove t.body;
        if (!b) {
            return False;
        }
        *HttpServerAsyncIo::HttpAsyncTarget target = remove t.target;
        if (target) {
            # the save of the dispatch context of a target that exists failed (qore#7011)
            remove target;
            runWithoutContext(remove b, kind);
            return False;
        }
        b();
        return True;
    }

    #! Ends the work item of a task whose runner could not call the controller, which was deleted, or that the pool
    #! canceled (qore#7011)
    /** Called by the task's runner (HttpAsyncSocketIoController::handlerTaskRunner()) when its run raised an exception
        before it reached HttpAsyncSocketIoController::runHandlerPoolTask(), which means that the runner could not call
        the controller (the pool outlived it).  A work item that a run took is not here any more, and nothing is done.

        The work item is ended as its kind says (HttpHandlerTaskKind): ordinary work is dropped, without calling it
        (qore#8088); code that must run once runs as it is; work that ends itself runs with \c aborting_task set, in
        this thread only, and only ends its work: the body of an HTTP/2 or HTTP/3 request does not run the request's
        handler (it cancels the request's preparation, closes the connection of an HTTP/2 request or resets the stream
        of an HTTP/3 request, and releases the stream, see
        @ref HttpServerAsyncIo::HttpAsyncTarget::cancelPreparedHttpRequest()
        "HttpAsyncTarget::cancelPreparedHttpRequest()"), and the drainer of a WebSocket connection processes no
        frame.  A body that is called runs as the runner would run it, with the pool's active count and the target's
        dispatch context, but without the controller; if the target's saveDispatchContext() raises an exception, it
        runs without the context (runWithoutContext()), and the exception is raised when it has run (a target that
        was deleted has no context, and raises none: see callTarget()).  An exception of the body is raised.  As in
        the runner, the work item (the target, the body and what they hold) is released
        before the pool's active count drops (runAbortedItem()).

        Also called by the pool's task cancel callback (HttpHandlerPool::cancelTask()) for a task that the pool
        canceled, in the pool's own thread, without the pool: the work item is ended without the pool's active count
        (the pool has stopped, and its object can have been deleted); and by the pool's task error callback for a task
        whose runner was never called (runForTaskError()), in the pool's worker.

        @param pool the pool whose worker runs the task, or @ref nothing for a task that the pool canceled or whose
        pool was deleted

        @return True if the work item was still here and was ended, False if a run took it
    */
    bool runAborted(*HttpHandlerPool pool) {
        # an active count that a run handed over is ended here too, after the work item, so that no path can strand
        # it (no run that hands one over leaves its work item to this method today: see runForTaskError())
        *Counter kept = remove kept_count;
        on_exit {
            if (kept) {
                kept.dec();
            }
        }
        # only one of the task's runner (after its run raised an exception), the pool's cancel callback and its error
        # callback (for a task whose runner was never called) finds the work item here
        if (!task.body) {
            return False;
        }
        *Counter count = HttpHandlerPool::enterEndedTask(pool);
        on_exit {
            if (count && handler_task_count) {
                handler_task_count = NOTHING;
                count.dec();
            }
        }
        runAbortedItem();
        return True;
    }

    #! Code that must run once and work that ends itself whose target's saveDispatchContext() raised an exception
    #! run without the dispatch context; ordinary work is dropped (qore#7011)
    /** Work that ends itself runs with \c aborting_task set, in this thread only: the body of a request ends the
        request without running its handler (see HttpAsyncSocketIoController::abortMultiplexedRequest()), and
        the drainer of a WebSocket connection processes no frame.  An exception of the body is raised.

        @param body the body, handed over (<tt>remove</tt>)
        @param kind the kind of the work item
    */
    static runWithoutContext(code<nothing()> body, HttpHandlerTaskKind kind) {
        if (kind == HttpHandlerTaskKind::Ordinary) {
            return;
        }
        if (kind == HttpHandlerTaskKind::SelfEnding) {
            aborting_task = True;
        }
        on_exit aborting_task = NOTHING;
        body();
    }

    #! Takes the work item and ends it for runAborted(); its frame releases the work item before runAborted() drops
    #! the pool's active count, as HttpAsyncSocketIoController::runHandlerBody() does for a run (qore#7011)
    private runAbortedItem() {
        *hash<auto> t = remove task;
        if (!t.body) {
            return;
        }
        *HttpAsyncTarget target = remove t.target;
        code<nothing()> body = remove t.body;
        if (kind == HttpHandlerTaskKind::Ordinary) {
            # dropped (qore#8088): released here, inside the pool's active count, without being called
            return;
        }
        auto save;
        bool saved;
        try {
            saved = callTarget(target, sub () { save = target.saveDispatchContext(); });
        } catch (hash<ExceptionInfo> ex) {
            runWithoutContext(remove body, kind);
            rethrow;
        }
        if (!saved) {
            # a target that was deleted, before the item ran or during the save, has no dispatch context to save (see
            # callTarget()), and is no error, as for the save of a task's run (qore#8116)
            runWithoutContext(remove body, kind);
            return;
        }
        on_exit {
            running_dispatch = NOTHING;
            # a target that the body deleted (qore#7996) or another thread deletes has no context to restore (see
            # restoreContext())
            restoreContext(target, save);
        }
        if (kind == HttpHandlerTaskKind::SelfEnding) {
            aborting_task = True;
        }
        on_exit aborting_task = NOTHING;
        body();
    }
}

#! The wait of a stop of the controller for its handler pool, which a task of the pool can release (qore#8109)
/** See HttpAsyncSocketIoController::waitPoolStop(): the thread that stops the pool sets it done; a task of the pool
    that waits for the stop releases it, so that the stop does not wait for the task's worker
*/
class HttpPoolStopWait {
    private {
        Mutex lck();
        Condition cond();
        bool done = False;
        bool rel = False;
    }

    #! The pool has stopped
    setDone() {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            done = True;
            cond.broadcast();
        });
    }

    #! A task of the pool waits for the stop
    release() {
        AutoLock al(lck);
        rel = True;
        cond.broadcast();
    }

    #! Returns @ref True if a task of the pool released the wait
    bool released() {
        AutoLock al(lck);
        return rel;
    }

    #! Waits until the pool has stopped or a task released the wait; returns @ref True if the pool had not stopped
    bool wait() {
        AutoLock al(lck);
        while (!done && !rel) {
            cond.wait(lck);
        }
        return !done;
    }
}

#! The memory that the bodies collected for the requests of each connection use (see HttpServer::DeferredRequestBody)
class DeferredBodySizes {
    public {
        #! the most bytes that are collected for the requests of one connection
        const MaxConnectionSize = 16 * 1024 * 1024;
    }

    private:internal {
        Mutex lck();
        hash<string, int> sizes;
    }

    #! Adds the size of a part; returns True if the connection has room for more
    bool add(string conn, int size) {
        AutoLock al(lck);
        return (sizes{conn} += size) < MaxConnectionSize;
    }

    #! Removes the size of a body
    release(string conn, int size) {
        AutoLock al(lck);
        if ((sizes{conn} -= size) <= 0) {
            remove sizes{conn};
        }
    }
}

#! The state of a request among the handler threads of its connection
enum HttpRequestPlaceState : int {
    #! the request waits
    Waiting = 0,
    #! the request has a handler thread, or is given one
    Taken = 1,
    #! the handler has returned and no thread reads the body of its answer, or the request was ended without a handler
    Ended = 2,
}

#! The stream of a request that waits for a handler thread
class HttpWaitingStream {
    #! Calls notifyIo() of the object when the client ends the stream or the connection, also if it has done so already
    abstract watch(object listener);

    #! Lets the data that arrives for the stream take nothing of what the client can send on its other streams
    abstract creditConnection();

    #! Ends the calls; returns True if the client has ended the stream or the connection
    abstract bool stopWatch();

    #! Returns True if the client has ended the stream or the connection
    abstract bool isGone();

    #! Releases the session's data of a stream that the client has ended
    abstract cleanup();

    #! Ends the stream; the client learns that the request was not processed, so that it can send it again
    abstract refuse();
}

class Http2WaitingStream inherits HttpWaitingStream {
    private:internal {
        Http2PollOperation h2op;
        Socket sock;
        int stream_id;
    }

    constructor(Http2PollOperation h2op, Socket sock, int stream_id) {
        self.h2op = h2op;
        self.sock = sock;
        self.stream_id = stream_id;
    }

    watch(object listener) {
        h2op.registerStreamListener(stream_id, listener);
    }

    creditConnection() {
        # an HTTP/2 connection has its credit when the data arrives
    }

    bool stopWatch() {
        h2op.deregisterStreamListener(stream_id);
        return isGone();
    }

    bool isGone() {
        return h2op.isStreamPeerClosed(stream_id);
    }

    cleanup() {
        sock.cleanupHttp2Stream(stream_id);
    }

    refuse() {
        h2op.refuseStream(stream_id);
    }
}

class Http3WaitingStream inherits HttpWaitingStream {
    private:internal {
        Http3ServerPollOperation h3op;
        Socket sock;
        int session_id;
        int stream_id;
    }

    constructor(Http3ServerPollOperation h3op, Socket sock, int session_id, int stream_id) {
        self.h3op = h3op;
        self.sock = sock;
        self.session_id = session_id;
        self.stream_id = stream_id;
    }

    watch(object listener) {
        h3op.registerStreamListener(session_id, stream_id, listener);
    }

    creditConnection() {
        h3op.creditWaitingStream(session_id, stream_id);
    }

    bool stopWatch() {
        # the end that the operation reports is reported only once; the session knows it until the dispatch has ended
        return h3op.deregisterStreamListener(session_id, stream_id) || isGone();
    }

    bool isGone() {
        return h3op.isStreamPeerClosed(session_id, stream_id);
    }

    cleanup() {
        sock.cleanupQuicStream(session_id, stream_id);
    }

    refuse() {
        h3op.refuseStream(session_id, stream_id);
    }
}

#! The place of a request among the handler threads of its connection
/** Nearly every request gets its place at once: what only a request that waits needs is made when it waits
*/
class HttpRequestPlace {
    public {
        #! the key of the connection
        string conn;
        #! the most handler threads of the connection
        int max;
        #! the key among the waiting requests of the connection; only for a request that waits
        *string id;
        #! changed only with the lock of the HttpConnectionPlaces object
        HttpRequestPlaceState state = HttpRequestPlaceState::Waiting;
        #! the number of requests with a place on the connection when this one got its place at its arrival
        int number = 0;
        #! True while a thread sets the waiting request up (see HttpConnectionPlaces::setUp()): only that thread uses
        #! the request's stream, and does afterwards what the others have decided; changed as the state is
        bool busy = False;
        #! True if a persistent session of the connection has started while a thread set the request up
        bool again = False;
        #! True if the client has ended the stream while a thread set the request up
        bool gone = False;
        #! True for the messages of a WebSocket; set before the place is taken
        bool messages = False;
        #! True for an extended CONNECT request, which can start a WebSocket; set before the request waits
        bool connect = False;
        #! True if a thread that reads the body of the answer gives the place back; only the thread that sends the
        #! answer uses this
        bool body_thread = False;
    }

    private:internal {
        HttpConnectionPlaces places;
        #! the object that the key of the connection was made from: no other connection gets the key while a handler of
        #! this one runs
        Socket conn_obj;
        #! only for a request that waits
        *HttpWaitingStream stream;
        *HttpDeferredBody deferred;
        *code<bool()> to_session;
        *code<nothing(HttpRequestPlace)> dispatch;
        #! True if this object has the calls for the end of the stream
        bool watching = False;
        #! the context in which the request arrived: it is dispatched in it, not in that of the handler that returned
        *CallContext ctx;
    }

    constructor(HttpConnectionPlaces places, string conn, Socket conn_obj, int max, *HttpWaitingStream stream,
            *HttpDeferredBody deferred, *code<bool()> to_session, *code<nothing(HttpRequestPlace)> dispatch) {
        self.places = places;
        self.conn = conn;
        self.conn_obj = conn_obj;
        self.max = max;
        if (stream) {
            id = get_object_unique_hash(self);
            self.stream = stream;
            self.deferred = deferred;
            self.to_session = to_session;
            self.dispatch = dispatch;
            ctx = get_call_context();
        }
    }

    #! Gives the place back; does nothing if this was done already
    /** Runs with the cancellation of the thread deferred: each lock is a cancellation point, and a place that is not
        given back is lost for the life of the connection
    */
    release() {
        defer_thread_cancel(\places.release(), self);
    }

    #! Gives the place back when the request has been handled, unless a thread that reads the body of its answer does so
    handlerReturned() {
        if (!body_thread) {
            release();
        }
    }

    #! Prepares a request that waits: it leaves the others when the client ends the stream
    /** Called by the thread that sets the request up

        @return True if a persistent session of the connection has the request now
    */
    bool prepare() {
        try {
            if (to_session) {
                # the session can register a listener for the stream, which must not be replaced or removed after that
                if (watching) {
                    watching = False;
                    if (stream.stopWatch()) {
                        clientGone();
                        return False;
                    }
                }
                if (giveToSession()) {
                    return True;
                }
            }
            stream.creditConnection();
            if (deferred) {
                # the body has the listener of the stream, and takes the data that arrives; it can have been discarded
                # before it had this object
                deferred.setPlace(self);
                if (deferred.getAbortError() || stream.isGone()) {
                    clientGone();
                }
            } else {
                watching = True;
                stream.watch(self);
            }
        } catch () {
            # the operation is closed
            clientGone();
        }
        return False;
    }

    #! Called when the client ends the stream or the connection
    notifyIo() {
        # no value if the request does not wait any more: a call can come late
        *HttpWaitingStream s = stream;
        if (s && s.isGone()) {
            clientGone();
        }
    }

    #! The client has ended the stream or the connection: a request that waits is not handled
    clientGone() {
        if (places.leave(self)) {
            endUnstarted(True);
        }
    }

    #! Gives the request to a callback thread, which dispatches it
    start() {
        with_call_context(ctx, sub () {
            # holds the request: nothing else does once the client has ended the stream, and the connection would never
            # get the place back
            HttpRequestPlace place = self;
            places.io.addTimerDelay(0ms, sub () { place.run(); });
        });
    }

    #! Dispatches the request
    run() {
        on_error abandon();
        if (begin()) {
            dispatchRequest();
        }
    }

    #! Decides what happens to a request that has its place now
    /** Runs with the cancellation of the thread deferred: each lock is a cancellation point, and a cancellation must
        not be taken for the end of the stream, or end the request without an answer

        @return True if the request must be dispatched; False if it was ended or given to a persistent session, and the
        connection has the place back
    */
    bool begin() {
        bool rv = False;
        defer_thread_cancel(sub () {
            places.tell("run", conn);
            # after this, a listener that the handler registers for the stream learns of its end; a collected body finds
            # out itself
            bool ended = False;
            bool closed = False;
            try {
                closed = places.isClosed();
                if (!closed) {
                    ended = deferred
                        ? (exists deferred.getAbortError() || stream.isGone())
                        : stream.stopWatch();
                }
            } catch () {
                # the operation is closed
                ended = True;
            }
            if (ended || closed) {
                # after a stop, no code of the request's target may run
                endUnstarted(ended);
                if (closed) {
                    places.tell("refuse", conn);
                }
                release();
                return;
            }
            # a persistent session of the connection can have started meanwhile
            if (to_session && giveToSession()) {
                release();
                return;
            }
            remove to_session;
            rv = True;
        });
        return rv;
    }

    #! Dispatches a request for which @ref begin() returned True; the caller calls @ref abandon() after an exception
    dispatchRequest() {
        code<nothing(HttpRequestPlace)> f = remove dispatch;
        f(self);
        remove stream;
        remove deferred;
    }

    #! Gives the place back and refuses the stream of a request that has no handler, as its dispatch has failed
    /** For example, the target was deleted by another thread at this moment, or this thread was canceled.  Without
        effect for a stream that has ended, and when it is called again
    */
    abandon() {
        defer_thread_cancel(sub () {
            release();
            remove dispatch;
            remove to_session;
            *HttpWaitingStream s = remove stream;
            *HttpDeferredBody b = remove deferred;
            try {
                if (b) {
                    b.release();
                }
                if (s) {
                    s.refuse();
                }
            } catch () {
                # the connection is closed
            }
        });
    }

    #! Returns True if the request can be given to a persistent session
    bool hasSessionCode() {
        return exists to_session;
    }

    private:internal bool giveToSession() {
        bool rv;
        try {
            rv = to_session();
        } catch () {
            # the filter of the session raised an error: the request is handled as another one
        }
        if (rv) {
            remove to_session;
            remove dispatch;
            remove stream;
        }
        return rv;
    }

    #! Ends the stream of a request whose handler does not run
    /** @param gone True if the client has ended the stream or the connection
    */
    endUnstarted(bool gone) {
        remove dispatch;
        remove to_session;
        *HttpWaitingStream s = remove stream;
        *HttpDeferredBody b = remove deferred;
        try {
            if (b) {
                b.release();
            } else {
                s.stopWatch();
            }
        } catch () {
            # the operation is closed
        }
        try {
            if (gone) {
                s.cleanup();
            } else {
                s.refuse();
            }
        } catch () {
            # the connection is closed
        }
    }
}

#! The requests of each HTTP/2 and HTTP/3 connection that have a handler thread or wait for one
/** A client can reset the stream of a request and send the next one while the handler of the first runs on, so the
    limit of the open streams of a connection does not limit its handler threads.  A request has its place until its
    handler has returned and a body of its answer that a thread must read has been read, also after a reset.  A request
    without a place waits, in the order of arrival; it leaves when the client ends its stream, so that no more requests
    can wait than the connection has open streams.

    No other lock is taken and no code is called while the lock is held.
*/
class HttpConnectionPlaces {
    public {
        #! starts the requests that have waited
        AsyncSocketIoController io;
        #! the least time between two log messages
        const LogInterval = 1s;

        #! the test hook (see HttpAsyncSocketIoController::dbgSetRequestPlaceHook())
        static *code<nothing(string, string, int, int)> hook;
    }

    private:internal {
        #! starts a request for a thread that runs in a sandbox (see startNext())
        static *code start_call = HttpConnectionPlaces::initStartCall();

        Mutex lck();
        #! the requests with a place, by connection
        hash<string, int> taken;
        #! those of them that the messages of WebSockets have
        hash<string, int> messages;
        #! the requests that wait, by connection, in the order of arrival
        hash<string, hash<string, HttpRequestPlace>> waiting;
        #! the connections with a request with a place for which a log message was made
        hash<string, bool> logged;
        #! the time of the last log message on the monotonic clock
        int last_log = 0;
        #! True while the controller is stopped
        bool closed = False;
    }

    constructor(AsyncSocketIoController io) {
        self.io = io;
    }

    #! Returns a place, or nothing if the request must wait
    /** @param conn the key of the connection
        @param max the most handler threads of the connection
        @param conn_obj the object that the key was made from
        @param connect True for an extended CONNECT request, and for a call that needs a free place in any case
    */
    *HttpRequestPlace take(string conn, int max, Socket conn_obj, bool connect = False) {
        HttpRequestPlace rv(self, conn, conn_obj, max);
        AutoLock al(lck);
        int n = taken{conn} ?? 0;
        # nothing waits on any connection in most cases
        if ((n >= max || waiting) && !canStart(conn, max, connect)) {
            return;
        }
        taken{conn} = ++n;
        rv.state = HttpRequestPlaceState::Taken;
        rv.number = n;
        return rv;
    }

    #! Returns True if a request that arrives can start; called with the lock held
    /** The limit applies, with one exception: if only messages of WebSockets have places, one request can start in any
        case.  WebSockets whose clients always send could stop the connection's requests for good otherwise.  This is
        not for a CONNECT request, whose WebSocket could take a further place then: the number of threads would have
        no limit.
    */
    private:internal bool canStart(string conn, int max, bool connect) {
        int n = taken{conn} ?? 0;
        return (n < max && !waiting{conn}) || (!connect && n == (messages{conn} ?? 0));
    }

    #! Returns a place for the messages of a WebSocket stream, also above the limit
    /** They never wait: a WebSocket has one such place (a second one only for the moment in which the task that has
        read its messages ends), and its request needed a free place itself, so the
        threads of a connection remain limited, and a client that ends its WebSockets while their messages are
        processed gets no further ones when the limit is reached

        @param conn the key of the connection
        @param max the most handler threads of the connection
        @param conn_obj the object that the key was made from
    */
    HttpRequestPlace takeForMessages(string conn, int max, Socket conn_obj) {
        HttpRequestPlace rv(self, conn, conn_obj, max);
        rv.messages = True;
        AutoLock al(lck);
        rv.number = (taken{conn} ?? 0) + 1;
        taken{conn} = rv.number;
        messages{conn} = (messages{conn} ?? 0) + 1;
        rv.state = HttpRequestPlaceState::Taken;
        return rv;
    }

    #! Lets a request wait; returns a message for the log or nothing
    /** @param place the request
    */
    *string wait(HttpRequestPlace place) {
        *string msg;
        bool start = False;
        # this thread can be canceled before the request is dispatched
        on_error if (start) {
            place.abandon();
        }
        # not canceled: see setUp()
        defer_thread_cancel(sub () {
            tell("arrive", place.conn);
            bool refuse = False;
            {
                AutoLock al(lck);
                string conn = place.conn;
                int n = taken{conn} ?? 0;
                place.state = HttpRequestPlaceState::Waiting;
                if (closed) {
                    place.state = HttpRequestPlaceState::Ended;
                    refuse = True;
                } else if (canStart(conn, place.max, place.connect)) {
                    # a handler has returned meanwhile
                    taken{conn} = n + 1;
                    place.state = HttpRequestPlaceState::Taken;
                    start = True;
                } else {
                    place.busy = True;
                    waiting{conn}{place.id} = place;
                    msg = getLogMessage(conn, n, "max_connection_handler_threads");
                }
            }
            if (refuse) {
                place.endUnstarted(False);
                tell("refuse", place.conn);
            } else if (!start) {
                tell("wait", place.conn);
                setUp(place);
            } else {
                start = place.begin();
            }
        });
        if (start) {
            place.dispatchRequest();
        }
        return msg;
    }

    #! Prepares a request that waits, and does what other threads have decided about it meanwhile
    /** A place that becomes free, the end of the stream, a stop and a new session of the connection can all come while
        the request is prepared.  They only change its state then, as two threads must not use its stream at a time: a
        handler that ran already could lose the listener that it has registered for the stream.  The request is busy
        when this is called.
    */
    private:internal setUp(HttpRequestPlace place) {
        # not canceled: a request that stays busy would never be started or ended
        defer_thread_cancel(sub () {
            while (True) {
                bool given = place.prepare();
                tell("prepared", place.conn);
                HttpRequestPlaceState state;
                {
                    AutoLock al(lck);
                    state = place.state;
                    if (place.again && !given && state == HttpRequestPlaceState::Waiting) {
                        place.again = False;
                        continue;
                    }
                    place.busy = False;
                    if (given && state == HttpRequestPlaceState::Waiting) {
                        place.state = HttpRequestPlaceState::Ended;
                        removeWaiting(place);
                    }
                }
                if (given) {
                    tell("leave", place.conn);
                    # does nothing if the request has not got a place meanwhile
                    release(place);
                } else if (state == HttpRequestPlaceState::Taken) {
                    startNext(place);
                } else if (state == HttpRequestPlaceState::Ended) {
                    place.endUnstarted(place.gone);
                    tell(place.gone ? "leave" : "refuse", place.conn);
                } else {
                    tell("ready", place.conn);
                }
                return;
            }
        });
    }

    #! Gives a place back, and starts the next request of the connection
    release(HttpRequestPlace place) {
        *HttpRequestPlace next;
        {
            AutoLock al(lck);
            if (place.state != HttpRequestPlaceState::Taken) {
                return;
            }
            next = releaseIntern(place);
        }
        tell("release", place.conn);
        startNext(next);
    }

    #! Starts a request that has a place now; one that cannot be started is refused and gives its place to the next one
    /** @param next the request
        @param task True if this is the task that @ref startInTask() submits
    */
    private:internal startNext(*HttpRequestPlace next, bool task = False) {
        while (next) {
            try {
                next.start();
                tell("start", next.conn);
                return;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "PERMISSION-DENIED" && !task && start_call) {
                    # the thread of a persistent session that runs in a sandbox cannot run code in the context in
                    # which another request arrived
                    try {
                        start_call(self, next);
                        return;
                    } catch () {
                        # refused
                    }
                }
                # the I/O controller is shutting down, for example
                next.endUnstarted(False);
                tell("refuse", next.conn);
            }
            AutoLock al(lck);
            next = releaseIntern(next);
        }
    }

    #! Creates the capability with which a sandboxed thread hands a request over to a task
    private:internal static *code initStartCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \HttpConnectionPlaces::startInTask());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Submits a task that starts a request; the task runs without the sandbox of the calling thread
    /** The request then runs in the context in which it arrived; nothing of the caller is run or kept
    */
    private:internal static startInTask(HttpConnectionPlaces places, HttpRequestPlace next) {
        Qore::AsyncIoController::submitTask(task: sub () {
            defer_thread_cancel(sub () {
                places.startNext(next, True);
            });
        });
    }

    #! Takes a request whose client has ended the stream out; returns True if the caller must end the request
    /** Returns False if the request does not wait any more, or if the thread that sets it up ends it
    */
    bool leave(HttpRequestPlace place) {
        bool busy = False;
        {
            AutoLock al(lck);
            if (place.state != HttpRequestPlaceState::Waiting) {
                return False;
            }
            place.state = HttpRequestPlaceState::Ended;
            removeWaiting(place);
            if (place.busy) {
                place.gone = True;
                busy = True;
            }
        }
        tell(busy ? "gone" : "leave", place.conn);
        return !busy;
    }

    #! Tells the test hook about an event
    tell(string event, string conn) {
        if (Option::HAVE_LIBRARY_DEBUGGING && hook) {
            try {
                int t;
                int w;
                {
                    AutoLock al(lck);
                    t = taken{conn} ?? 0;
                    w = waiting{conn}.size();
                }
                hook(event, conn, t, w);
            } catch () {
                # ignored
            }
        }
    }

    #! Refuses the requests that wait
    /** @param prefix only those of the connections whose key starts with this
        @param close True if no request can wait after this until open() is called
    */
    refuseWaiting(*string prefix, bool close = False) {
        # each client must be told, also when the calling thread is canceled
        defer_thread_cancel(sub () {
            list<HttpRequestPlace> l = ();
            {
                AutoLock al(lck);
                if (close) {
                    closed = True;
                }
                foreach string conn in (keys waiting) {
                    if (prefix && !conn.startsWith(prefix)) {
                        continue;
                    }
                    foreach HttpRequestPlace place in (waiting{conn}.iterator()) {
                        place.state = HttpRequestPlaceState::Ended;
                        # the thread that sets a request up ends it
                        if (!place.busy) {
                            push l, place;
                        }
                    }
                    remove waiting{conn};
                }
            }
            foreach HttpRequestPlace place in (l) {
                place.endUnstarted(False);
                tell("refuse", place.conn);
            }
            tell(close ? "close" : "swept", prefix ?? "");
        });
    }

    #! A persistent session of a connection has started: the requests that wait and belong to it are given to it
    /** The session's thread can wait for them, and it has a place itself
    */
    sessionStarted(string conn) {
        # each request that is busy must be set up, also when the calling thread is canceled
        defer_thread_cancel(sub () {
            tell("session", conn);
            list<HttpRequestPlace> l = ();
            {
                AutoLock al(lck);
                if (waiting{conn}) {
                    foreach HttpRequestPlace place in (waiting{conn}.iterator()) {
                        if (place.busy) {
                            place.again = True;
                        } else if (place.hasSessionCode()) {
                            place.busy = True;
                            push l, place;
                        }
                    }
                }
            }
            foreach HttpRequestPlace place in (l) {
                setUp(place);
            }
        });
    }

    #! Returns True while the controller is stopped
    bool isClosed() {
        AutoLock al(lck);
        return closed;
    }

    #! Requests can wait again
    open() {
        AutoLock al(lck);
        closed = False;
    }

    #! Returns the numbers of requests with a place and of those that wait; for tests
    hash<auto> getCounts() {
        AutoLock al(lck);
        return {
            "taken": taken,
            "waiting": map {$1.key: $1.value.size()}, waiting.pairIterator(),
        };
    }

    #! Returns a message for the log if the client of a connection can open no more streams, once for a connection
    *string getStreamLimitMessage(HttpRequestPlace place) {
        AutoLock al(lck);
        return getLogMessage(place.conn, place.number, "the streams that its client can have open");
    }

    #! Returns the message for the first request of a connection that waits, or nothing; called with the lock held
    private:internal *string getLogMessage(string conn, int n, string limit) {
        if (logged{conn}) {
            return;
        }
        int now = clock_get_monotonic_us();
        if (last_log && now - last_log < get_duration_microseconds(LogInterval)) {
            # a later request of the connection makes the message
            return;
        }
        logged{conn} = True;
        last_log = now;
        return sprintf("connection %y uses %d handler threads: its next requests wait until enough of them have "
            "ended (%s)", conn, n, limit);
    }

    private:internal removeWaiting(HttpRequestPlace place) {
        remove waiting{place.conn}{place.id};
        if (!waiting{place.conn}) {
            remove waiting{place.conn};
        }
    }

    #! Gives a place to a request that waits; returns it if the caller must start it; called with the lock held
    private:internal *HttpRequestPlace takeWaiting(HttpRequestPlace next) {
        removeWaiting(next);
        next.state = HttpRequestPlaceState::Taken;
        # the thread that sets a request up starts it
        return next.busy ? NOTHING : next;
    }

    #! Gives a place back; returns the request that has it now if the caller must start it; called with the lock held
    private:internal *HttpRequestPlace releaseIntern(HttpRequestPlace place) {
        place.state = HttpRequestPlaceState::Ended;
        string conn = place.conn;
        if (place.messages && !--messages{conn}) {
            remove messages{conn};
        }
        if (waiting{conn}) {
            # with the messages of WebSocket streams, more places than the limit can be taken
            if (taken{conn} <= place.max) {
                return takeWaiting(waiting{conn}.firstValue());
            }
            # only messages have places: one request can start (see canStart())
            if (!place.messages && taken{conn} - 1 == (messages{conn} ?? 0)) {
                foreach HttpRequestPlace next in (waiting{conn}.iterator()) {
                    if (!next.connect) {
                        return takeWaiting(next);
                    }
                }
            }
        }
        if (!--taken{conn}) {
            remove taken{conn};
            remove logged{conn};
        }
    }
}

#! What the bodies of HTTP/2 and HTTP/3 requests that are collected before the dispatch have in common
/** The collected part counts for the connection until a thread has the request.  If the client ends the stream or the
    connection before that, the body is discarded at once, and the request is not handled.
*/
class HttpDeferredBody inherits HttpServer::DeferredRequestBody {
    private {
        AsyncSocketIoController io;
        DeferredBodySizes sizes;
        #! the key of the connection
        string conn;
        #! the bytes counted for the connection; only the thread that adds data uses it before the dispatch
        int counted = 0;
        #! reports a request that is not handled, as its client is gone
        code<nothing(hash<auto>)> report;
        #! dispatches the request; removed when it is called
        *code<nothing(HttpDeferredBody)> cb;
        #! the place of the request among the handler threads of its connection, if the request waits for it
        *HttpRequestPlace place;
        #! the place of the request while it waits for a thread, if their number has a limit
        *HttpWaitingRequest waiting;
    }

    constructor(AsyncSocketIoController io, DeferredBodySizes sizes, string conn, HttpServer::HttpListenerInterface listener,
            code<nothing(hash<auto>)> report, code<nothing(HttpDeferredBody)> cb) : DeferredRequestBody(listener) {
        self.io = io;
        self.sizes = sizes;
        self.conn = conn;
        self.report = report;
        self.cb = cb;
    }

    #! Sets the place that the request waits for: it is told when the client is gone
    setPlace(HttpRequestPlace place) {
        self.place = place;
    }

    #! Adds a part that has arrived; returns True if the request is to be dispatched
    private bool addPart(binary part) {
        counted += part.size();
        return add(part, sizes.add(conn, part.size()));
    }

    #! Dispatches the request; called once
    private dispatchRequest() {
        code<nothing(HttpDeferredBody)> f = remove cb;
        f(self);
    }

    bool take() {
        # after this, a listener that the handler registers for the stream learns of its end
        if (stopWatch()) {
            clientGone();
        }
        if (!settle(False)) {
            return False;
        }
        sizes.release(conn, counted);
        return True;
    }

    #! Releases the body when its request has ended
    /** Runs with the cancellation of the thread deferred: each lock is a cancellation point, and the body would count
        for the connection from then on
    */
    release() {
        defer_thread_cancel(sub () {
            if (isDispatched()) {
                letGo();
                discardRest();
            }
        });
    }

    #! Sets the place that the request gives back when its client is gone
    setWaiting(HttpWaitingRequest waiting) {
        self.waiting = waiting;
        # the client can be gone already
        if (getAbortError()) {
            waiting.clientGone();
        }
    }

    #! Ends a request whose client is gone; returns False if the request is to be dispatched
    /** Runs with the cancellation of the thread deferred, as release()
    */
    bool endAborted() {
        return defer_thread_cancel(bool sub () {
            *hash<auto> error = getAbortError();
            if (!error) {
                return False;
            }
            if (letGo()) {
                discardRest();
                report(error);
            }
            return True;
        });
    }

    #! Discards the body of a dispatched request that no thread has yet: the client has ended the stream or connection
    /** Runs with the cancellation of the thread deferred, as release(): the report calls the target, which can leave
        the thread canceled, and the request would go on waiting for a place
    */
    private clientGone() {
        defer_thread_cancel(sub () {
            hash<auto> error = {
                "err": "HTTP-BODY-INCOMPLETE",
                "desc": "the stream or the connection ended before a thread could handle the request",
            };
            if (letGo(error)) {
                if (*HttpWaitingRequest w = waiting) {
                    w.clientGone();
                }
                discardRest();
                cleanupStream();
                report(error);
            }
            if (*HttpRequestPlace p = remove place) {
                p.clientGone();
            }
        });
    }

    #! Discards the collected part if no thread has the request; returns True if this was done by this call
    private:internal bool letGo(*hash<auto> error) {
        if (!settle(True, error)) {
            return False;
        }
        stopWatch();
        sizes.release(conn, counted);
        return True;
    }

    #! Ends the calls of notifyIo() for the end of the stream; returns True if the client has ended it already
    private abstract bool stopWatch();

    #! Discards the data that was not collected yet
    private discardRest() {
    }

    #! Releases the session's data of the stream
    private abstract cleanupStream();
}

#! The body of an HTTP/2 request that is collected before the request is dispatched
/** The I/O thread puts the data in the queue and calls notifyIo() on a callback worker; the thread that handles the
    request reads the rest from the queue.
*/
class Http2DeferredBody inherits HttpDeferredBody {
    private:internal {
        #! has a maximum size, so that a client cannot send more than that while no thread is free for the request
        Queue queue(16);
        #! serializes the reads before the dispatch
        Mutex read_lck();
        #! the timer that ends the wait for data
        *int timer;
        Http2PollOperation h2op;
        Socket sock;
        int stream_id;
    }

    constructor(AsyncSocketIoController io, DeferredBodySizes sizes, string conn, HttpServer::HttpListenerInterface listener,
            Http2PollOperation h2op, Socket sock, int stream_id, code<nothing(hash<auto>)> report,
            code<nothing(HttpDeferredBody)> cb) : HttpDeferredBody(io, sizes, conn, listener, report, cb) {
        self.h2op = h2op;
        self.sock = sock;
        self.stream_id = stream_id;
    }

    *Queue getQueue() {
        return queue;
    }

    #! Takes the data that has arrived; after the dispatch, only the end of the stream matters
    notifyIo() {
        bool go = False;
        {
            AutoLock al(read_lck);
            while (!go && !isDispatched() && queue.size()) {
                auto item = queue.get();
                switch (item.typeCode()) {
                    case NT_BINARY: go = addPart(item); break;
                    # the end of the body, or the error that it ended with
                    case NT_HASH: go = end(item); break;
                    default: go = end(); break;
                }
            }
            if (go && timer) {
                io.cancelTimer(remove timer);
            }
        }
        if (isDispatched() && h2op.isStreamPeerClosed(stream_id)) {
            clientGone();
        }
        if (go) {
            dispatchRequest();
        }
    }

    #! Waits for the next data without a thread
    startTimer() {
        AutoLock al(read_lck);
        if (!isDispatched()) {
            timer = io.addTimerDelay(getWait(), \checkTime(), conn);
        }
    }

    #! The queue takes no more data, so that the stream can end
    private discardRest() {
        queue.setError("HTTP-BODY-RELEASED", "the request has been handled");
    }

    private bool stopWatch() {
        h2op.deregisterStreamListener(stream_id);
        # the operation keeps the record of the end for a listener that is registered later
        return h2op.isStreamPeerClosed(stream_id);
    }

    private cleanupStream() {
        try {
            sock.cleanupHttp2Stream(stream_id);
        } catch () {
            # the connection is closed
        }
    }

    #! The timer: data that has arrived since it was started moves the time
    private:internal checkTime() {
        {
            AutoLock al(read_lck);
            remove timer;
            if (isDispatched()) {
                return;
            }
            int wait = getWait();
            if (wait > 1) {
                timer = io.addTimerDelay(wait, \checkTime(), conn);
                return;
            }
            if (!timedOut()) {
                return;
            }
        }
        dispatchRequest();
    }
}

#! The body of an HTTP/3 request that is collected before the request is dispatched
/** An operation of the I/O controller waits for each part, one at a time; the thread that handles the request reads the
    rest from the stream.
*/
class Http3DeferredBody inherits HttpDeferredBody {
    private:internal {
        Http3ServerPollOperation h3op;
        Socket sock;
        int session_id;
        int stream_id;
    }

    constructor(AsyncSocketIoController io, DeferredBodySizes sizes, string conn, HttpServer::HttpListenerInterface listener,
            Http3ServerPollOperation h3op, Socket sock, int session_id, int stream_id,
            code<nothing(hash<auto>)> report, code<nothing(HttpDeferredBody)> cb)
            : HttpDeferredBody(io, sizes, conn, listener, report, cb) {
        self.h3op = h3op;
        self.sock = sock;
        self.session_id = session_id;
        self.stream_id = stream_id;
    }

    #! Waits for the next part without a thread
    start() {
        try {
            AbstractPollOperation<auto> op = sock.startPollReadQuicStreamData(session_id, stream_id);
            # the operation holds this object until its completion has run
            Http3DeferredBody body @= self;
            io.submit(<SocketPollOperationInfo>{
                "sock": sock,
                "spop": new DelegatingPollOperation(op, sub (hash<SocketPollResultInfo> result) {
                    body.received(op, result);
                }),
                "owner": conn,
                # the shared UDP socket has other operations
                "key": sprintf("%s:%d:body", conn, stream_id),
                "to": milliseconds(getWait()),
                "has_on_complete": True,
            });
        } catch (hash<ExceptionInfo> ex) {
            # the thread that handles the request gets the error
            if (end({"err": ex.err, "desc": ex.desc})) {
                dispatchRequest();
            }
        }
    }

    #! Called when the client has ended the stream or the connection while the request waits for a thread
    notifyIo() {
        if (h3op.isStreamPeerClosed(session_id, stream_id)) {
            clientGone();
        }
    }

    private dispatchRequest() {
        try {
            # until now, the read of the next part reported the end of the stream
            h3op.registerStreamListener(session_id, stream_id, self);
        } catch () {
            # the server is stopping: the dispatch ends the request
        }
        HttpDeferredBody::dispatchRequest();
    }

    private bool stopWatch() {
        return h3op.deregisterStreamListener(session_id, stream_id);
    }

    private cleanupStream() {
        try {
            sock.cleanupQuicStream(session_id, stream_id);
        } catch () {
            # the session is closed
        }
    }

    #! Takes a part that has arrived
    private:internal received(AbstractPollOperation<auto> op, hash<SocketPollResultInfo> result) {
        bool go;
        if (*hash<ExceptionInfo> ex = result.ex) {
            go = (ex.err == "SOCKET-POLL-TIMEOUT" || ex.err == "SOCKET-TIMEOUT")
                ? timedOut()
                : end({"err": ex.err, "desc": ex.desc});
        } else if (result.canceled) {
            # the operation has no output, as at the end of a complete body
            go = end({
                "err": "HTTP-BODY-INCOMPLETE",
                "desc": "the server stopped reading the request body before its end",
            });
        } else if (*binary part = op.getOutput()) {
            go = addPart(part);
            if (!go) {
                start();
            }
        } else {
            go = end();
        }
        if (go) {
            dispatchRequest();
        }
    }
}

#! A loan of the HTTP/1.1 dispatch and the handler-pool share of a thread (see
#! HttpAsyncSocketIoController::lendDispatch(); qore#7011)
class HttpDispatchLoan {
    public {
        #! the dispatch that the lending thread ran, while it is lent
        *Counter dispatch;
        #! the dispatch that the borrowing thread ran before it took the loan
        *Counter borrower_dispatch;
        #! the pool of the borrowing thread before it took the loan
        *ThreadPool borrower_pool;
        #! the controller that made the loan
        *object owner;
        #! True while another thread has taken the loan
        bool borrowed;
        #! True once the loan was given back
        bool returned;
        #! the active-task counter of the lending thread's pool, whose share the lending thread gave up
        *Counter pool_count;
        #! the pool of the lending thread
        *ThreadPool pool;
    }
}

#! The work item of one submission to the handler pool, which only the worker of that submission takes (qore#7494)
/** A task of the pool runs with the context (sandbox restrictions and provenance) of the code that submitted it: the
    work item is handed to the worker of its own submission, never to a worker submitted by other code
*/
class HttpHandlerHandoff {
    public {
        #! the place of the request while it waits for a thread, if their number has a limit
        *HttpWaitingRequest waiting;
    }

    private {
        *hash<auto> task;
    }

    constructor(object target, code body) {
        task = {"target": target, "body": body};
    }


    #! Submits code of the given kind with HttpAsyncSocketIoController::submitToHandlerPool() of \a c (and so with an
    #! override of it), qore#7011
    /** The kind is passed to the handoff of the submission (an HttpTaskHandoff) in the thread-local variable
        \c submitting_task_kind,
        which the first handoff made in this thread takes, and which is cleared when this call returns: an override of
        submitToHandlerPool() calls the base method once for the code that it is given (it can wrap it), before it
        submits anything else (see HttpAsyncSocketIoController::submitToHandlerPool()).

        @param c the controller whose handler pool runs the code
        @param kind the kind of the work: never HttpHandlerTaskKind::Ordinary, which plain submitToHandlerPool() calls
        give
        @param target the async target whose dispatch hooks should wrap the call
        @param body the code; handed over (<tt>remove</tt>) by the caller

        @throw any exception raised by submitToHandlerPool()
    */
    static submitOfKind(HttpAsyncSocketIoController c, HttpHandlerTaskKind kind, HttpAsyncTarget target,
            code<nothing()> body) {
        submitting_task_kind = kind;
        on_exit submitting_task_kind = NOTHING;
        c.submitToHandlerPool(target, remove body);
    }

    #! Returns the work item and releases the handoff's reference to it; the worker calls it once
    *hash<auto> take() {
        if (waiting) {
            waiting.started();
        }
        *hash<auto> rv = remove task;
        return rv;
    }

    #! Ends the HTTP/1.1 dispatch of a task whose runner the pool's worker never called; called in that worker
    /** With the pool's identity and active count, as in a task (HttpAsyncSocketIoController::runDispatchPoolTask()):
        the target's cancelPreparedHttpRequest() can stop the controller, whose stop then knows that it runs in the
        pool

        @param pool the pool, or @ref nothing if it was deleted
    */
    abortRefusedDispatch(*HttpHandlerPool pool) {
        # the run or the runner took the work item
        if (!task.body) {
            return;
        }
        # an interruption of the program must not keep the dispatch from ending; the count is taken within the deferral
        # as well, as in runForTaskError()
        defer_thread_cancel(sub () {
            *Counter count = HttpHandlerPool::enterEndedTask(pool);
            on_exit {
                running_dispatch = NOTHING;
                if (count && handler_task_count) {
                    handler_task_count = NOTHING;
                    count.dec();
                }
            }
            abortDispatch();
        });
    }

    #! Ends the HTTP/1.1 dispatch of a task that cannot take the work item (qore#7784)
    /** Called by the pool's task cancel callback when the pool canceled the task (HttpHandlerPool::cancelTask()),
        by the pool's task error callback for a task whose runner was never called (abortRefusedDispatch()), and
        by the runner of the dispatch's task (HttpAsyncSocketIoController::dispatchTaskRunner()) when its run raised
        an exception, which, before the work item was taken, means that the runner could not call the controller,
        which was deleted (the pool outlived it).  A work item that a run took is not here any more: the run ended
        the dispatch, and nothing is done.  The body, which is the request's dispatch closure, is called with
        \c aborting_dispatch set, in this thread only, so a body that a task runs never takes it for an abort: it
        ends the dispatch without the request (the target's preparation of the request is canceled and the connection
        closed, then the count ends), through static methods that do so also when the controller was deleted.

        A canceled task's abort runs in the pool's own thread with the context of the task's submission (its sandbox
        scope, run-time parse options and caller Program), as the pool's cancel callbacks do; it runs only the
        controller's code, the controller's logger and the request's target's cancelPreparedHttpRequest(), and no
        code of the request's handlers

        @return @ref True if the abort ended the dispatch (the work item was here: no run took it), @ref False if
        nothing was left to end
    */
    bool abortDispatch() {
        *hash<auto> t = remove task;
        if (!t.body) {
            return False;
        }
        aborting_dispatch = <ExceptionInfo>{
            "err": "HTTP-DISPATCH-NOT-RUN",
            "desc": "the request's task did not run: the handler pool canceled it or could not run it, or the "
                "controller was deleted",
        };
        on_exit aborting_dispatch = NOTHING;
        try {
            t.body();
        } catch (hash<ExceptionInfo> ex) {
            # not expected: the body ends its dispatch without raising an exception
            @assert(False, sprintf("%s: %s", ex.err, ex.desc));
        }
        return True;
    }
}

#! Code that is handed over to the thread that runs it, or given back to its submitter if no thread takes it (qore#7986)
/** The closure that runs it (getRunner()) refers only to this object: the submitter keeps no reference to the code,
    so the code is released in the thread that runs it, when it has run (in a task of the handler pool: inside the
    worker's active count), also when that thread ends before the submission returns.  The code is taken once: by
    the runner or by the submitter of a submission that failed
    (HttpAsyncSocketIoController::submitToHandlerPoolOrGiveBack())
*/
class HttpHandlerWorkItem {
    private {
        *code<nothing()> body;
    }

    constructor(code<nothing()> body) {
        self.body = remove body;
    }

    #! Returns the code and releases this object's reference to it; only the first call returns it
    *code<nothing()> take() {
        return remove body;
    }

    #! Returns a closure that takes the code of the given work item and runs it; it does nothing if the code was taken
    /** Static, so that the closure refers only to the work item
    */
    static code<nothing()> getRunner(HttpHandlerWorkItem item) {
        return sub () {
            *code<nothing()> body = item.take();
            if (body) {
                body();
            }
        };
    }
}

#! One call of the heartbeat message callback of an event stream
/** The task in the handler pool owns it: the stream can end, and be destroyed, before the task runs
*/
class SseHeartbeatCall {
    private:internal {
        #! The call waits for a thread
        const Waiting = 0;
        #! A thread runs the call
        const Running = 1;
        #! The call has ended
        const Over = 2;
        #! The call never runs, and the stream has not been told
        const Aborted = 3;

        Mutex m();
        int state = Waiting;
        #! The time of the submission, from the monotonic clock in microseconds
        int submitted_us = clock_get_monotonic_us();
        #! Set when the stream has sent its fixed message in place of the message of this call
        bool replaced = False;
    }

    #! Called by the thread that takes the call; returns @ref False "False" if there is nothing to do any more
    bool begin() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        bool rv = False;
        # a cancelled thread gets no lock without the deferral, and the stream would wait for the call for good
        defer_thread_cancel(sub () {
            AutoLock al(m);
            rv = state == Waiting && !replaced;
            state = rv ? Running : Over;
        });
        return rv;
    }

    #! Called if the call never runs
    abort() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        # see begin()
        defer_thread_cancel(sub () {
            AutoLock al(m);
            if (state == Waiting) {
                state = Aborted;
            }
        });
    }

    #! Called when the call has ended
    end() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        # see begin()
        defer_thread_cancel(sub () {
            AutoLock al(m);
            state = Over;
        });
    }

    #! Returns what the stream does when it looks at its heartbeat while this is its last call
    /** @param interval_ms the heartbeat interval
        @param fixed set to @ref True "True" if the stream sends its fixed message now

        @return the number of milliseconds until the next heartbeat is due; no value if it is due now
    */
    *int check(int interval_ms, reference<bool> fixed) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        AutoLock al(m);
        switch (state) {
            case Waiting:
                # no thread has taken the call: it makes no message later in addition
                replaced = True;
                fixed = True;
                return;
            case Running:
                # its message is sent when it returns, in addition
                fixed = True;
                return;
            case Aborted:
                state = Over;
                fixed = True;
                return;
        }
        int rest = interval_ms - (clock_get_monotonic_us() - submitted_us) / 1000;
        if (rest > 0) {
            return rest;
        }
    }

    #! Returns the code that makes and sends the message
    /** Static, so that it refers only to the call and to the closures of the stream, which do not keep the stream
    */
    static code<nothing()> getBody(SseHeartbeatCall call, code<*code<string()>()> get_callback,
            *code<nothing(string)> warn, binary fixed, code<nothing(string)> send) {
        return sub () {
            if (!call.begin()) {
                return;
            }
            on_exit call.end();
            *code<string()> cb;
            try {
                cb = get_callback();
            } catch (hash<ExceptionInfo> ex) {
                # the stream was destroyed while the call waited for its thread, or cannot be used
            }
            if (!cb) {
                return;
            }
            *binary msg = HttpServerAsyncIo::SseEventFormat::callHeartbeatMessageCallback(cb, warn);
            if (exists msg && msg.empty()) {
                # an empty message is a heartbeat that is not sent
                return;
            }
            try {
                send(binary_to_string(msg ?? fixed, "UTF-8"));
            } catch (hash<ExceptionInfo> ex) {
                # the stream has ended, or was dropped for its bound, which is logged
            }
        };
    }
}

#! Calls the heartbeat message callback of one event stream on the handler pool
/** The controller gives one to each event stream that it serves.  The class is not public, so that no other code can
    make one: the code of a handler cannot choose the thread on which its callback runs.
*/
class SseHeartbeatRunner {
    private:internal {
        #! The longest time in milliseconds that a heartbeat waits for the message of its call
        const MaxMessageWait = 1000;

        #! has the first call run on a handler thread, or the second one if it ends without running the first; returns
        #! False, and runs neither, if there is no handler thread
        code<bool(code<nothing()>, code<nothing()>)> submit;
        Mutex m();
        #! The last call
        *SseHeartbeatCall call;
    }

    constructor(code<bool(code<nothing()>, code<nothing()>)> submit) {
        self.submit = submit;
    }

    #! Has the message of a heartbeat that is due made and sent on a handler thread
    /** Only one call runs at a time.  It is called by the timer (HTTP/2, HTTP/3) or by the poll operation (HTTP/1.x)
        of the stream, again after the time that it returns, unless data is sent meanwhile: if the call has not ended
        then, the stream sends its fixed message; a call that no thread has taken makes none then.

        @param interval_ms the heartbeat interval
        @param get_callback returns the callback; no value if the stream has ended
        @param warn the callback that logs a warning, if any
        @param fixed the message that is sent if the callback fails
        @param send sends the message

        @return the number of milliseconds after which the stream looks at its heartbeat again, or no value if the
        caller must send the fixed message now: the last call has not ended, or there is no handler thread
    */
    *int start(int interval_ms, code<*code<string()>()> get_callback, *code<nothing(string)> warn, binary fixed,
            code<nothing(string)> send) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        SseHeartbeatCall c();
        {
            AutoLock al(m);
            if (call) {
                bool send_fixed = False;
                *int rest = call.check(interval_ms, \send_fixed);
                if (rest || send_fixed) {
                    return rest;
                }
            }
            call = c;
        }
        on_error c.end();
        if (submit(SseHeartbeatCall::getBody(c, get_callback, warn, fixed, send), sub () { c.abort(); })) {
            return max(1, min(interval_ms / 2, MaxMessageWait));
        }
        c.end();
        return;
    }
}

#! The operation that sends an HTTP/1.x response, with the object for the log value of its request
/** Used only if the server has a log callback (see HttpAsyncSocketIoController::setLogCallback())
*/
class HttpResponsePollOperation inherits DelegatingPollOperation {
    public {
        #! the object for the log value of the request
        auto log_context;
    }

    constructor(AbstractPollOperation op, code on_complete, timeout stall_timeout, int min_rate, timeout rate_window,
            auto log_context) : DelegatingPollOperation(op, on_complete, NOTHING, stall_timeout, min_rate,
                rate_window) {
        self.log_context = log_context;
    }
}

#! The after_send callback of a response, which only the task that reports the response's result takes (qore#7989)
/** The callback (@ref HttpServerAsyncIo::HttpRequestResultInfo::after_send "HttpRequestResultInfo::after_send", or
    the callback given to the \c watch_response_send closure of an HTTP/2 or HTTP/3 request) is put behind this object
    when the controller gets it: the connection's information, the result of a deferred response, the watch of a
    multiplexed response's transmission and the frames that report the result hold only this object.  The first
    report of the result claims it (claim()), so that the callback is called once, with the first result; the task
    that calls the callback takes it (getCall()), so that the callback, and what it captures, is released in that
    task: in a task of the handler pool, inside the worker's active count, whichever thread releases this object last
*/
class HttpAfterSendHolder {
    public {
        #! the object with the log value of the request, if any (see HttpAsyncSocketIoController::logRequest())
        auto log_context;
    }

    private {
        #! the callback, until the call takes it
        *code<nothing(bool)> callback;
        #! set until the result is claimed
        *bool unclaimed = True;
    }

    constructor(code<nothing(bool)> callback, auto log_context) {
        self.callback = remove callback;
        self.log_context = log_context;
    }

    #! Returns @ref True "True" for the first call only, whose caller reports the result to the callback
    bool claim() {
        return remove unclaimed ?? False;
    }

    #! Returns the callback and releases this object's reference to it; only the first call returns it
    *code<nothing(bool)> take() {
        return remove callback;
    }

    #! Returns a call that takes the callback of the given holder and calls it with the given result
    /** Static, so that the call refers only to the holder; the callback is released in the thread that runs the
        call, when it returns
    */
    static code<nothing()> getCall(HttpAfterSendHolder holder, bool sent) {
        return sub () {
            *code<nothing(bool)> callback = holder.take();
            if (callback) {
                callback(sent);
            }
        };
    }
}

#! RAII guard that releases an unclaimed in-flight connection slot when a queued persistent request entry ends
/** Holds a weak reference to the controller so it cannot form a reference cycle or keep a stopped controller alive.
*/
class HttpInFlightSlotGuard {
    private {
        *HttpAsyncSocketIoController ctrl;
        string uh;
        code<nothing(*HttpAsyncSocketIoController, string, int)> clear_fn;
        int slot_id = 0;
    }

    constructor(HttpAsyncSocketIoController ctrl, string uh,
            code<nothing(*HttpAsyncSocketIoController, string, int)> clear_fn) {
        self.ctrl := ctrl;
        self.uh = uh;
        self.clear_fn = clear_fn;
    }

    arm(int sid) {
        slot_id = sid;
    }

    destructor() {
        if (slot_id) {
            clear_fn(ctrl, uh, slot_id);
        }
    }
}

#! The active-task counter for this worker's pool. A stop in the worker releases its share before waiting for peers.
thread_local *Counter handler_task_count;

#! The pool whose worker runs the task, including the destruction of the submitted callable.
thread_local *ThreadPool running_handler_pool;

#! The counter of the HTTP/1.1 dispatch that the current thread runs
/** Set by the dispatch's task in the handler pool, and on the callback dispatcher worker while the dispatch runs there
    (its inline request, the preparation of the request, and the end of a dispatch whose submission to the handler
    pool failed), and cleared when the dispatch ends; a drain that the dispatch's thread waits for (the stop of a
    server that a request stops or releases) ends the dispatch's count first, as the dispatch ends only when the drain
    has returned (see HttpAsyncSocketIoController::waitDrain(), qore#6508)
*/
thread_local *Counter running_dispatch;

#! The key of the HTTP/2 or HTTP/3 connection whose request the current thread runs in the handler pool
/** Set by the request's task (the thread-local variables of a pool thread are cleared after each task); a wait for
    the drain of the request's own listener (a stop of the listener that the request runs) does not wait for this
    connection, which ends only when the wait has returned (see HttpAsyncSocketIoController::waitListenerDrain(),
    qore#7692)
*/
thread_local *string running_stream_conn;

#! Set while the body of an HTTP/1.1 dispatch is called only to end the dispatch, as its task cannot run it: the error
#! (see HttpAsyncSocketIoController::runDispatchBody(), qore#7769, and HttpHandlerHandoff::abortDispatch(), for a task
#! that never took its work item, qore#7784); set in the calling thread only around that call
thread_local *hash<ExceptionInfo> aborting_dispatch;

#! The counts of the submissions of connection operations that the current thread is in, which stops wait for, and
#! which a stop that the thread runs releases while it runs (see HttpAsyncSocketIoController::stop() and
#! HttpAsyncSocketIoController::submitCountedConnectionOp(), qore#8097)
thread_local *list<Counter> submitting_conn_counts;

#! The number of releases of the counts of the current thread's submissions of connection operations (see
#! HttpAsyncSocketIoController::releaseThreadSubmissions()): a submission whose count was released while code that it
#! called ran checks the controller again (HttpAsyncSocketIoController::submitCountedConnectionOp(), qore#8097)
thread_local *int submission_releases;
#! Set while work that ends itself (HttpHandlerTaskKind::SelfEnding: the body of an HTTP/2 or HTTP/3 request of the
#! controller, the drainer of a WebSocket connection) is called only to end its work, as its task cannot run it: its
#! controller was deleted before the task could call it, the pool canceled the task, or the target's dispatch context
#! could not be saved (see HttpTaskHandoff::runAborted() and HttpTaskHandoff::runWithoutContext(), qore#7011):
#! the body runs no user code then (no request handler, no frame); set in the calling thread only around that call
thread_local *bool aborting_task;

#! What a task of HttpAsyncSocketIoController::submitToHandlerPool() does with its work item when it cannot run it
#! normally (qore#7011)
/** A task cannot run its work item normally when its runner cannot call the controller, which was deleted (the pool
    outlived it), when the pool cancels it (HttpHandlerPool::cancelTask()), or when the target's
    saveDispatchContext() raises an exception
*/
enum HttpHandlerTaskKind : int {
    #! code given to HttpAsyncSocketIoController::submitToHandlerPool(): dropped without the controller (qore#8088)
    #! and when the dispatch context cannot be saved
    Ordinary = 0,
    #! code given to HttpAsyncSocketIoController::submitToHandlerPoolOrGiveBack(), which must run once (the result of
    #! a response's transmission, the end of a stream, the end of a WebSocket connection): it runs, without the
    #! controller, or without the dispatch context
    Terminal = 1,
    #! work that ends itself: its body runs with \c aborting_task set, in which it only ends its work, without user
    #! code: the body of an HTTP/2 or HTTP/3 request of the controller (it cancels the request's preparation and
    #! releases its stream without running its handler) and the drainer of a WebSocket connection (it drops the
    #! connection's received frames, releases its claim and finishes the operation if its result was handed to it,
    #! see HttpWebSocketPollOperation::handlerPoolDrain())
    SelfEnding = 2,
}

#! The kind of the work that HttpAsyncSocketIoController::submitTaskOfKind() submits, for the handoff that
#! HttpAsyncSocketIoController::submitToHandlerPool() makes in the same thread, which takes it (qore#7011)
thread_local *HttpHandlerTaskKind submitting_task_kind;

#! Returns the character sets and the media type of a request for its header information
/** HTTP/1.x requests get them from Socket::readHTTPHeader() (\c "charset", \c "body-content-type" and
    \c "accept-charset"); the HTTP/2 and HTTP/3 requests, whose headers the controller decodes itself, get the same
    values from the same rules (get_http_content_type_info(), get_http_accept_charset()), so that a handler sees the
    same \c hdr."content-type", \c cx."header-info" and \c cx."response-encoding" for every HTTP version (qore#6318,
    qore#6333).  The values of a repeated \c Accept-Charset header (a list from HTTP/2; HTTP/3 joins them itself) are
    combined into one list, as for HTTP/1.x (RFC 9110 section 5.3; qore#6445); of a repeated \c Content-Type, the
    last value is used for HTTP/2, while HTTP/3 gives the values joined into one, which is used as it is.

    @param hdr the request headers

    @return the \c "accept-charset" key of the header information, and the \c "charset" and
    \c "body-content-type" keys with a Content-Type
*/
hash<auto> sub http_request_header_info(hash<auto> hdr) {
    auto ac = http_get_field(hdr, "accept-charset");
    if (ac.typeCode() == NT_LIST) {
        ac = (select ac, $1.typeCode() == NT_STRING).join(", ");
    }
    hash<auto> rv = {"accept-charset": get_http_accept_charset(ac.typeCode() == NT_STRING ? ac : NOTHING)};
    auto ct = http_get_field(hdr, "content-type");
    if (ct.typeCode() == NT_LIST) {
        ct = ct.last();
    }
    if (ct.typeCode() != NT_STRING) {
        return rv;
    }
    hash<HttpContentTypeInfo> info = get_http_content_type_info(ct);
    rv.charset = info.charset;
    if (exists info.body_content_type) {
        rv."body-content-type" = info.body_content_type;
    }
    return rv;
}

#! Counts one connection for a drain (see design/http-server-drain.md)
/** The token is carried in the connection's entry (HttpActiveConnectionInfo), which every state change of the
    connection copies, so it is released, and the drain's Counter decremented, when the connection is gone
*/
class HttpDrainToken {
    private {
        #! the Counters of the drains that count the connection: that of the server's drain, that of the drain of
        #! the connection's listener, or both (qore#7692)
        list<Counter> cs = ();
        #! the Counters of the drains that do not count the connection (see exempt())
        list<Counter> exempt_cs = ();
    }

    private:internal {
        #! makes a token that belongs to the module, whoever calls make()
        /** Created when the module is initialized; nothing if it was initialized by code that cannot create it
        */
        static *code make_call = HttpDrainToken::initMakeCall();
    }

    constructor(*Counter c) {
        if (c) {
            add(c);
        }
    }

    #! Returns a new token; tokens are only made here
    /** An object belongs to the code that makes it: if that code is sandboxed and is interrupted, the methods of the
        object fail from then on in every thread.  The thread that makes a token is often the one that stops the server
        or the listener, while the threads that serve the connection use the token (qore#10329)
    */
    static HttpDrainToken make(*Counter c) {
        # nothing also if the static variables of the module were released when the program ends
        *code make = make_call;
        HttpDrainToken rv = make ? make() : new HttpDrainToken();
        if (c) {
            # not in the build: the counter can belong to code of another isolation domain than the caller's
            rv.add(c);
        }
        return rv;
    }

    private:internal static *code initMakeCall() {
        try {
            # by name: a direct call is refused when the module is parsed, if it is loaded with restrictions
            return call_static_method("SandboxManager", "createTrustedBuildCall", \HttpDrainToken::makeIntern());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    private:internal static HttpDrainToken makeIntern() {
        return new HttpDrainToken();
    }

    #! Counts the connection for another drain; the controller's lock must be held
    add(Counter c) {
        c.inc();
        push cs, c;
    }

    #! Returns @ref True if the connection is counted by the drain of the given Counter, or exempt from it
    bool counts(Counter c) {
        foreach Counter i in (cs) {
            if (i === c) {
                return True;
            }
        }
        foreach Counter i in (exempt_cs) {
            if (i === c) {
                return True;
            }
        }
        return False;
    }

    #! Stops counting the connection for the drain of the given Counter, which no longer counts it either when the
    #! entry is written again; the controller's lock must be held
    /** For the connection of a request that waits for the drain of its own listener: the drain does not wait for the
        connection, which ends only when the wait has returned (qore#7692)
    */
    exempt(Counter c) {
        for (int i = 0; i < cs.size(); ++i) {
            if (cs[i] === c) {
                splice cs, i, 1;
                c.dec();
                break;
            }
        }
        push exempt_cs, c;
    }

    destructor() {
        foreach Counter c in (cs) {
            c.dec();
        }
    }
}

#! The state of the drain of a listener whose stop has started (qore#7692)
/** Created for every listener that the controller registers (HttpAsyncSocketIoController::listener_states), and found
    by its listener object on the paths of a drain; a request's dispatch is counted by the Counter of its listener
    (HttpListenerInterface::getDispatchCounter()), so that the connections' entries, which are copied on every request,
    carry nothing for it.  Its fields are written with the controller's lock held
*/
class HttpListenerDrainState {
    public {
        #! The listener object of the listener's connections (their entries' \c listener member)
        object listener_obj;

        #! Counts the HTTP/1.1 requests of the listener that are dispatched to a handler: such a connection has no
        #! entry until the request's result has been handled; the Counter of the listener
        #! (@ref HttpServer::HttpListenerInterface::getDispatchCounter() "HttpListenerInterface::getDispatchCounter()"),
        #! or the controller's own one
        Counter dispatch_count;

        #! Counts the connections of the listener that the drain of the listener waits for (see HttpDrainToken)
        Counter drain_conns();

        #! Set when the drain of the listener starts: each of its connections closes when it has answered its
        #! requests
        bool draining = False;

        #! Set when the connections of the listener that are left have been closed
        bool closed = False;

        #! The monotonic time (microseconds) at which the drain of the listener stops waiting
        int deadline_us = 0;

        #! The drain token of an HTTP/3 listener, released when the listener's operation ends after its last session
        #! has been drained
        *HttpDrainToken h3_token;

        #! Set when the operation of an HTTP/3 listener has ended, and is not submitted again (qore#8016)
        bool h3_op_ended = False;

        #! The connections that the drain does not count: those of the HTTP/2 requests that wait for the drain of
        #! their own listener (see HttpAsyncSocketIoController::endOwnStreamConnection()): key -> True
        hash<string, bool> exempt = {};
    }
}


#! Internal hashdecl for listener info
hashdecl HttpListenerInfo {
    #! The number of the registration of the listener: a listener that is removed and added again under the same
    #! hash has another one, so that work scheduled for the earlier registration can tell it is stale
    int registration;

    #! The listener socket
    Socket listener;

    #! Target for callbacks
    HttpAsyncTarget target;

    #! True for SSL listeners
    bool ssl = False;

    #! SSL certificate (SSLCertificate object or PEM/DER data)
    *union<SSLCertificate, string, binary> cert;

    #! SSL private key (SSLPrivateKey object or PEM/DER data)
    *union<SSLPrivateKey, string, binary> key;

    #! HTTP version mode
    string http_version = HttpVersionMode::Auto;

    #! SSL verify flags for client certificate verification
    int ssl_verify_flags = SSL_VERIFY_NONE;

    #! Accept all certificates (including self-signed)
    bool ssl_accept_all_certs = True;

    #! True to capture remote (client) certificates
    bool get_remote_certs = False;

    #! Maximum request body size in bytes (0 = unlimited)
    int max_request_body_size = 0;

    #! HTTP listener object for handler dispatch (used for QUIC/HTTP/3 listeners)
    *HttpServer::HttpListenerInterface http_listener;
    #! The unique hash of \c http_listener, which is kept for a listener object that is deleted (qore#8017)
    *string http_listener_hash;

    #! Numeric local socket info captured when the listener is registered
    *hash<auto> socket_info;

    #! The address (and port) of the listener, read when a TCP listener is registered, which names it in the
    #! messages of failed TLS handshakes; not set if its socket could not tell it then
    *string desc;

    #! The Http3ServerPollOperation accepting QUIC connections (QUIC listeners only)
    /** Used by reloadListenerCertificateByHttpListener() to stage a TLS-material
        swap that the H3 op applies on the I/O thread without contending for the
        udp_sock's mutex.
    */
    *Http3ServerPollOperation h3op;

    #! The number of the listener's current operation, or \c 0 if none runs (QUIC listeners only)
    int h3op_seq = 0;

    #! @ref True if the certificate was replaced since the listener was added (QUIC listeners only)
    /** The listener's next operation is given the current certificate then, as the operation that the new one was given
        to can end before it takes it over
    */
    bool h3_cert_reloaded = False;

    #! @ref False if the listener's operation fails repeatedly, so that HTTP/3 is not to be announced (QUIC listeners
    #! only); see HttpAsyncSocketIoController::setH3Available()
    bool h3_available = True;

    #! The last state of #h3_available that the listener's target was told
    bool h3_notified = True;

    #! @ref True while a thread tells the listener's target the state of #h3_available
    bool h3_notifying = False;

    #! The connection entry of the requests of a QUIC listener, which each request copies (QUIC listeners only)
    /** It holds the listener's target, so that a request does not assign the target to its entry: a copy of an entry
        keeps a target that another thread has deleted, while its assignment raises an exception, which ended the
        listener's operation (qore#8067).  Its \c stream_op is the listener's current operation (see
        submitQuicAcceptOp()), and its \c cx is the listener's context: the entry is the listener's, not that of a
        request, whose context is given with the request
    */
    hash<HttpActiveConnectionInfo> h3_conn;

    #! Shared connection limit counter for this listener (and its paired QUIC/TCP listener, if any)
    *HttpConnectionLimit conn_limit;
}

#! Internal hashdecl for active connection info
hashdecl HttpActiveConnectionInfo {
    #! The socket
    Socket sock;

    #! Held while this TCP connection is open; its destructor releases the connection slot once
    *HttpConnectionSlot conn_slot;

    #! Set while the server or the connection's listener drains: counts the connection until its last copy of this
    #! entry is released
    *HttpDrainToken drain_token;


    #! The listener interface for handler dispatch and logging
    *HttpServer::HttpListenerInterface listener;

    #! Connection context
    hash<auto> cx;

    #! Target for callbacks
    HttpAsyncTarget target;

    #! Connection state
    string state = HttpConnectionState::Idle;

    #! SSL handshake poll operation (for "ssl_handshake" state)
    *AbstractPollOperation ssl_op;

    #! Stream operation (for SSE/WebSocket/HTTP2)
    *AbstractPollOperation stream_op;

    #! Keep-alive poll operation (for KeepAlive state, HTTP/1.x optimization)
    *HttpKeepAlivePollOperation keep_alive_op;

    #! Keep-alive timeout
    timeout ttl = DefaultIdleTimeout;

    #! HTTP version mode
    string http_version = HttpVersionMode::Auto;

    #! True if this is an HTTP/2 connection
    bool is_http2 = False;

    #! True if SSL/TLS is active for this connection
    bool ssl = False;

    #! Pending streaming state type (set during header send before SSE/WS transition)
    *string pending_stream_type;

    #! Pending streaming operation (set during header send before SSE/WS transition)
    *AbstractPollOperation pending_stream_op;

    #! Parsed headers (saved during ReadBody state for dispatch after body is read)
    *hash<auto> pending_hdr;

    #! Header parsing info (saved during ReadBody state for dispatch after body is read)
    *hash<auto> pending_header_info;

    #! The size of the request body that is read in the ReadBody state
    *int pending_body_size;

    #! The start of its read on the monotonic clock in milliseconds
    *int pending_body_start;

    #! The time to wait for its first part in milliseconds
    *int pending_body_wait;

    #! The body, if it was not complete with its first part
    *HttpServer::PendingRequestBody pending_body;

    #! The after_send callback of the HTTP/1.x response sent in the SendStreamResponse state, or whose send waits for
    #! its delay in the ResponseDelay state (qore#7989)
    *HttpAfterSendHolder after_send;

    #! True if the connection is returned to the idle pool once the response with after_send has been sent
    /** Set only for a response that had an after_send callback, also if the connection refused the callback (see
        HttpAsyncSocketIoController::writeResponseEntry())
    */
    bool return_to_idle_after_send = False;

    #! True to suppress error logging if sending a half-closed body 400 response fails (EPIPE/ECONNRESET; qore#10277)
    bool suppress_send_error_log = False;
}

#! Internal delayed-response timer info
hashdecl HttpDelayedResponseInfo {
    #! Timer ID on the shared async controller
    int timer_id;

    #! Connection/session owner used for cancellation and callback drain
    string owner;
}

#! The HTTP async I/O controllers that a destroyed async target replaces itself in (qore#8116)
/** Each controller registers a callback that holds it by a weak reference; HttpAsyncTarget's destructor calls every
    callback (see HttpAsyncSocketIoController::replaceDestroyedTarget()).  The callbacks are called without the
    registry's lock held: a controller's lock, which a callback takes, can be held by a thread that destroys a target,
    and a callback of a controller that is destroyed meanwhile raises an exception, which is ignored
*/
class HttpTargetRegistry {
    private:internal {
        #! the callbacks of the registered controllers, by key
        static hash<string, code<nothing(HttpServerAsyncIo::HttpAsyncTarget)>> callbacks = {};
        #! the lock of \c callbacks and \c seq
        static Mutex lck();
        #! the number of the last registration
        static int seq = 0;
    }

    #! Registers a controller's callback; returns its key
    static string add(code<nothing(HttpServerAsyncIo::HttpAsyncTarget)> callback) {
        AutoLock al(lck);
        string key = string(++seq);
        callbacks{key} = callback;
        return key;
    }

    #! Removes a controller's registration
    /** A controller can be destroyed when the program ends, after the static variables of this class (when a module
        that is released later holds it, for example): the registrations are gone then, and the controller still stops
    */
    static del(string key) {
        *Mutex m = lck;
        if (!m) {
            return;
        }
        AutoLock al(m);
        remove callbacks{key};
    }

    #! Replaces the target that is destroyed in the entries of every registered controller; raises no exception
    static targetDestroyed(HttpServerAsyncIo::HttpAsyncTarget target) {
        if (target instanceof DeletedTargetRefusal) {
            return;
        }
        try {
            hash<string, code<nothing(HttpServerAsyncIo::HttpAsyncTarget)>> cbs;
            {
                AutoLock al(lck);
                cbs = callbacks;
            }
            foreach code<nothing(HttpServerAsyncIo::HttpAsyncTarget)> cb in (cbs.iterator()) {
                try {
                    cb(target);
                } catch () {
                }
            }
        } catch () {
        }
    }
}

#! The stops of the controllers that exist, which are called when the program ends
/** As Priv::ServerExitStops of the HttpServer module, for the controllers that no server has: a controller that a
    module holds is released after the variables of the modules were destroyed, when the tasks of its handler pool can
    no longer set the thread-local variables that end their requests.  The controller of a server is normally stopped
    with it before; if it is stopped here first, the stop of the server finds it stopped.  Each stop holds its
    controller by a weak reference
*/
class ControllerExitStops {
    private:internal {
        #! the stops, by the key that add() returns; each change is a single operation, which needs no Mutex: a thread
        #! of the parent process could hold one for ever in a child process made with fork()
        static hash<string, code<nothing()>> stops = {};
    }

    #! Adds the stop of an object; returns the key of the entry
    static string add(object obj, code<nothing()> stop) {
        string key = get_fork_generation() + "." + get_object_unique_hash(obj);
        stops{key} = stop;
        return key;
    }

    #! Removes an entry; does nothing if the static variables of this class are gone
    static del(string key) {
        if (stops{key}) {
            remove stops{key};
        }
    }

    #! Stops the controllers that are left, one after the other; raises no exception
    /** A child process made with fork() leaves out those of its parent, whose threads it does not have
    */
    static stopAll() {
        string process = get_fork_generation() + ".";
        foreach hash<auto> i in (stops.pairIterator()) {
            if (!i.key.startsWith(process)) {
                continue;
            }
            code<nothing()> stop = i.value;
            try {
                stop();
            } catch () {
                # the controller is being destroyed, which stops it
            }
        }
    }
}

#! The async target of an HTTP/3 listener whose own target was deleted (qore#8016), and of the entry of an HTTP/1.1
#! connection whose request is refused because its target was deleted (qore#8091)
/** A deleted object is no value for its class type (qore#7760): this target takes the deleted target's place in the
    listener's operation, which keeps running, so that the sessions of the listener are served until they end.  Each
    request is answered with 503 (Service Unavailable) before it is dispatched, and the first one stops the
    listener's accepts (it refuses new sessions and sends its sessions a \c GOAWAY notice), which is logged once (see
    HttpAsyncSocketIoController::stopAcceptingOfDeletedQuicTarget()).  The listener's accepts are not stopped before
    a request, as the operation's other completions (a handshake, for example) can come first.  A request of a session
    that a dedicated handler thread serves (a persistent session) goes to that thread, as before the target was
    deleted, and not to this target.
*/
class DeletedTargetRefusal inherits HttpServerAsyncIo::HttpAsyncTarget {
    private {
        #! the controller, by a weak reference: the controller holds the operation that holds this target
        *HttpServerAsyncIo::HttpAsyncSocketIoController ctrl;
        #! the hash that the HTTP/3 listener is registered with; no value for the entry of an HTTP/1.1 connection whose
        #! request is refused (qore#8091)
        *string owner;
    }

    constructor(HttpServerAsyncIo::HttpAsyncSocketIoController ctrl, *string owner) {
        self.ctrl := ctrl;
        self.owner = owner;
    }

    #! Refuses the request, and stops the listener's accepts
    *hash<HttpServerAsyncIo::HttpRequestResultInfo> prepareHttpRequest(
            hash<HttpServerAsyncIo::HttpConnectionInfo> info) {
        *HttpServerAsyncIo::HttpAsyncSocketIoController c = ctrl;
        if (c && owner) {
            c.stopAcceptingOfDeletedQuicTarget(owner);
        }
        return DeletedTargetRefusal::refusal();
    }

    #! Refuses the request (it is refused by prepareHttpRequest() before it can be dispatched)
    hash<HttpServerAsyncIo::HttpRequestResultInfo> onHttpRequest(hash<HttpServerAsyncIo::HttpConnectionInfo> info) {
        return DeletedTargetRefusal::refusal();
    }

    onIdleTimeout(Socket sock, *HttpServer::HttpListenerInterface listener, hash<auto> cx) {
    }

    onError(Socket sock, hash<ExceptionInfo> ex, *HttpServer::HttpListenerInterface listener, *hash<auto> cx) {
    }

    onSseDisconnect(Socket sock, *HttpServer::HttpListenerInterface listener, hash<auto> cx) {
    }

    onWebSocketFrame(Socket sock, hash<HttpServerAsyncIo::WebSocketFrameInfo> frame,
            *HttpServer::HttpListenerInterface listener, hash<auto> cx) {
    }

    onWebSocketClose(Socket sock, int code, string reason, *HttpServer::HttpListenerInterface listener,
            hash<auto> cx) {
    }

    #! The answer of a request; also of one whose target was deleted after the request tested it (qore#8067)
    static hash<HttpServerAsyncIo::HttpRequestResultInfo> refusal() {
        return <HttpServerAsyncIo::HttpRequestResultInfo>{
            "code": 503,
            "hdr": {"Content-Type": "text/plain"},
            "body": "Service Unavailable",
            "close": True,
        };
    }
}

#! The counts of the submissions of connection operations of a thread, released for a stop or a wait for a stop (see
#! HttpAsyncSocketIoController::releaseThreadSubmissions(), qore#8097)
hashdecl HttpReleasedSubmissionsInfo {
    #! the thread's list of the counts of its submissions, restored afterwards
    list<Counter> held;

    #! the counts that were decremented, and that are incremented again afterwards
    list<Counter> released = ();
}

#! One-shot notifier poll op that drains server-authority multiplexed resumes on the host callback dispatcher (qore#9767)
class HttpServerResumeNotifierOp inherits AsyncSocketIo::NotifierPollOperation {
    private {
        code<nothing()> on_signal;
        code<nothing(hash<SocketPollResultInfo>)> on_end;
    }

    constructor(EventNotifier notifier, code<nothing()> on_signal,
            code<nothing(hash<SocketPollResultInfo>)> on_end) : NotifierPollOperation(notifier) {
        self.on_signal = on_signal;
        self.on_end = on_end;
    }

    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (result.canceled || result.ex) {
            on_end(result);
            return;
        }
        on_signal();
    }
}

#! Coordinates ownership of a multiplexed stream's single poll-operation listener slot.
class StreamListenerSlot {
    private {
        const KindFree = 0;
        const KindRaw = 1;
        const KindExclusive = 2;

        Mutex lck();
        #! Non-zero token of the current listener owning the slot; 0 when free
        int active_token = 0;
        #! Ownership kind of active_token (KindFree, KindRaw, or KindExclusive)
        int active_kind = KindFree;
        #! True once register_fn has been entered for active_token
        bool registered = False;
        #! True while deregister_fn is running for active_token (blocks new claims until removed)
        bool releasing = False;
        int next_token = 0;
        code<nothing(object)> register_fn;
        code<nothing()> deregister_fn;
    }

    constructor(code<nothing(object)> register_fn, code<nothing()> deregister_fn) {
        self.register_fn = register_fn;
        self.deregister_fn = deregister_fn;
    }

    #! Reserves the slot and returns a positive token.
    /** @param replaceable if True (used by HTTP/3 \c register_stream_listener), replaces an existing
        \c KindRaw registration without error while still refusing a slot held by \c KindExclusive
        (\c watch_stream_close or \c register_sse_close_notify) or currently being released.
        @throw HTTP-STREAM-LISTENER-ERROR the slot is occupied and cannot be replaced
    */
    int reserve(bool replaceable = False) {
        AutoLock al(lck);
        if (active_token) {
            if (replaceable && active_kind == KindRaw && !releasing) {
                active_token = ++next_token;
                # Keep registered unchanged: the previous raw listener is still installed in the poll
                # operation, so a concurrent deregister_stream_listener() arriving before register()
                # still removes it.
                return active_token;
            }
            throw "HTTP-STREAM-LISTENER-ERROR",
                "a stream listener is already registered for this stream";
        }
        active_token = ++next_token;
        active_kind = replaceable ? KindRaw : KindExclusive;
        registered = False;
        return active_token;
    }

    #! Registers @a listener for @a token. On error, removes from poll op first, then frees the slot
    #! inside defer_thread_cancel() so cancelled threads cannot leave a stale listener behind.
    register(int token, object listener) {
        {
            AutoLock al(lck);
            if (active_token != token || releasing) {
                return;
            }
            registered = True;
        }
        try {
            register_fn(listener);
        } catch () {
            defer_thread_cancel(sub () {
                release(token);
            });
            rethrow;
        }
    }

    #! Removes the listener from the poll operation first, then frees the slot. Cancellation-safe and idempotent.
    release(int token) {
        defer_thread_cancel(sub () {
            bool do_deregister = False;
            {
                AutoLock al(lck);
                if (active_token != token || releasing) {
                    return;
                }
                releasing = True;
                do_deregister = registered;
            }
            on_exit {
                AutoLock al(lck);
                if (active_token == token) {
                    active_token = 0;
                    active_kind = KindFree;
                    registered = False;
                    releasing = False;
                }
            }
            if (do_deregister) {
                try {
                    deregister_fn();
                } catch () {}
            }
        });
    }

    #! Releases a KindRaw slot (HTTP/3 deregister_stream_listener) without disturbing an exclusive watch/SSE slot.
    releaseRaw() {
        defer_thread_cancel(sub () {
            int tok = 0;
            {
                AutoLock al(lck);
                if (active_token && active_kind == KindRaw && !releasing) {
                    tok = active_token;
                }
            }
            if (tok) {
                release(tok);
            }
        });
    }
}

#! One-shot stream-close listener for watch_stream_close.
class StreamCloseWatcher {
    private {
        Mutex lck();
        *code<nothing()> callback;
        bool done = False;
        code<bool()> closed_check;
        StreamListenerSlot slot;
        int token;
        #! logs an exception of the callback; it holds the controller, so it is released with the callback
        *code<nothing(hash<ExceptionInfo>)> log_error;
    }

    constructor(code<nothing()> callback, code<bool()> closed_check, StreamListenerSlot slot, int token,
            code<nothing(hash<ExceptionInfo>)> log_error) {
        self.callback = callback;
        self.closed_check = closed_check;
        self.slot = slot;
        self.token = token;
        self.log_error = log_error;
    }

    #! Called on registration, peer reset/close, connection/session close, or stream data wakeup.
    /** Ignores wakeups while the stream is still open; when peer-closed, marks done, removes the listener
        before freeing the slot, and invokes the callback at most once inside defer_thread_cancel()
        (logging any callback exception at DEBUG so controller workers and sibling streams are unaffected).
    */
    nothing notifyIo() {
        if (!closed_check()) {
            return;
        }
        defer_thread_cancel(sub () {
            *code<nothing()> cb;
            *code<nothing(hash<ExceptionInfo>)> log_cb;
            {
                AutoLock al(lck);
                if (done) {
                    return;
                }
                done = True;
                cb = remove callback;
                log_cb = remove log_error;
            }
            slot.release(token);
            if (cb) {
                try {
                    cb();
                } catch (hash<ExceptionInfo> ex) {
                    try {
                        log_cb(ex);
                    } catch () {}
                }
            }
        });
    }

    #! Stops watching the stream and suppresses any future callback delivery. Cancellation-safe and idempotent.
    nothing unwatch() {
        defer_thread_cancel(sub () {
            bool need_release = False;
            {
                AutoLock al(lck);
                if (!done) {
                    done = True;
                    remove callback;
                    remove log_error;
                    need_release = True;
                }
            }
            if (need_release) {
                slot.release(token);
            }
        });
    }
}

} # namespace Priv
#! @endcond
