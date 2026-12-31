# -*- mode: qore; indent-tabs-mode: nil -*-
/*  HttpClientIoSharedOwner.qc Copyright 2026 Qore Technologies, s.r.o.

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

# The cases of the HttpClientIoSharedOwner-<n>.qtest tests: each runs one part of them, as together they take more than
# three minutes in a debug build, and together they run every case (see addPartCase())

#! Answers at once, or when the test releases the answer for the paths that begin with /hold
class SharedOwnerHandler inherits AbstractHttpRequestHandler {
    private {
        Mutex m();
        Condition cond();
        #! path -> the requests received
        hash<string, int> requests = {};
        #! path -> True once its answer is released
        hash<string, bool> released = {};
        bool stopped = False;
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        # the path is given without its leading slash
        string path = "/" + cx.url.path;
        {
            AutoLock al(m);
            ++requests{path};
            cond.broadcast();
            if (path =~ /hold/) {
                while (!released{path} && !stopped) {
                    cond.wait(m);
                }
            }
        }
        return makeResponse(200, path =~ /large/ ? strmul("x", 300000) : "{\"ok\": true}",
            {"Content-Type": MimeTypeJson});
    }

    #! Waits until the given number of requests for the path was received
    waitFor(string path, int count = 1) {
        AutoLock al(m);
        while ((requests{path} ?? 0) < count) {
            if (cond.wait(m, 60s)) {
                throw "TEST-TIMEOUT", sprintf("%d request(s) for %y received", requests{path} ?? 0, path);
            }
        }
    }

    release(string path) {
        AutoLock al(m);
        released{path} = True;
        cond.broadcast();
    }

    stop() {
        AutoLock al(m);
        stopped = True;
        cond.broadcast();
    }
}

#! Forwards TCP connections to a server; it can hold new connections, and close the open ones
class Relay {
    private {
        Socket listener();
        int port;
        int target_port;
        Mutex m();
        Condition cond();
        bool open = True;
        bool stopped = False;
        int accepted = 0;
        list<Socket> socks = ();
        Counter running(1);
    }

    constructor(int target_port) {
        self.target_port = target_port;
        listener.bindINET("127.0.0.1", 0, True);
        port = listener.getSocketInfo().port;
        listener.listen();
        background acceptLoop();
    }

    int getPort() {
        return port;
    }

    int getAccepted() {
        AutoLock al(m);
        return accepted;
    }

    #! New connections are accepted, but nothing is forwarded until openGate() is called
    closeGate() {
        AutoLock al(m);
        open = False;
    }

    openGate() {
        AutoLock al(m);
        open = True;
        cond.broadcast();
    }

    waitForAccepted(int count) {
        AutoLock al(m);
        while (accepted < count) {
            if (cond.wait(m, 60s)) {
                throw "TEST-TIMEOUT", sprintf("%d connection(s) accepted", accepted);
            }
        }
    }

    #! Closes the open connections
    drop() {
        list<Socket> l;
        {
            AutoLock al(m);
            l = socks;
            socks = ();
        }
        # close() ends the reads of the forwarding threads; shutdown() is refused while a thread reads
        map $1.close(), l;
    }

    stop() {
        {
            AutoLock al(m);
            stopped = True;
            open = True;
            cond.broadcast();
        }
        listener.shutdown();
        listener.close();
        drop();
        running.waitForZero();
    }

    private acceptLoop() {
        on_exit running.dec();
        while (True) {
            Socket peer;
            try {
                peer = listener.accept();
            } catch () {
                return;
            }
            if (TestConnectionCount::rejectForeign(peer)) {
                continue;
            }
            {
                AutoLock al(m);
                ++accepted;
                socks += peer;
                cond.broadcast();
            }
            running.inc();
            background forward(peer);
        }
    }

    private forward(Socket peer) {
        on_exit running.dec();
        {
            AutoLock al(m);
            while (!open) {
                cond.wait(m);
            }
            if (stopped) {
                return;
            }
        }
        Socket server();
        try {
            server.connectINET("127.0.0.1", target_port);
        } catch () {
            peer.close();
            return;
        }
        {
            AutoLock al(m);
            socks += server;
        }
        running.inc();
        background copyData(server, peer);
        copyLoop(peer, server);
    }

    private copyData(Socket from, Socket to) {
        on_exit running.dec();
        copyLoop(from, to);
    }

    private copyLoop(Socket from, Socket to) {
        try {
            while (*binary b = from.recvBinary()) {
                to.send(b);
            }
        } catch () {
        }
        # one direction ended: the connection ends
        from.close();
        to.close();
    }
}

#! A Program that a sandbox restricts, in an isolation domain of its own
class RestrictedCaller {
    public {
        SandboxManager manager();
        Program pgm;
    }

    private {
        Queue result();
    }

    constructor(string name, bool network = False) {
        manager.setNetworkDefaultPolicy(network);
        manager.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        manager.setIsolationDomain(name);
        pgm = new Program(PO_NEW_STYLE | (PO_LOCKDOWN & ~PO_NO_THREAD_CLASSES));
        pgm.setSandboxManager(manager);
        pgm.parse("auto sub run(code c) { return c(); }", name);
    }

    #! Runs the closure as a call of the restricted Program
    auto run(code c) {
        return pgm.callFunction("run", c);
    }

    #! Runs the closure in another thread
    start(code c) {
        background runIntern(c);
    }

    #! Returns the outcome of the closure given to start(): its result, or the error code
    auto getResult() {
        *hash<auto> h = result.get(60s);
        return exists h.err ? h.err : h.val;
    }

    private runIntern(code c) {
        try {
            result.push({"val": run(c)});
        } catch (hash<ExceptionInfo> ex) {
            result.push({"err": ex.err});
        }
    }
}

#! Makes the requests of the callers with the clients that the test shares
class SharedRequests {
    public {
        #! as host code offers a client to restricted code: only the policy of the caller is masked
        const Call = SandboxManager::createSystemPolicyCall(\SharedRequests::request());
        const CallStream = SandboxManager::createSystemPolicyCall(\SharedRequests::stream());
        const CallAsync = SandboxManager::createSystemPolicyCall(\SharedRequests::async());
        const CallAsyncKept = SandboxManager::createSystemPolicyCall(\SharedRequests::asyncKept());
        const CallRest = SandboxManager::createSystemPolicyCall(\SharedRequests::rest());
        const CallRestAsync = SandboxManager::createSystemPolicyCall(\SharedRequests::restAsync());

        #! the last Future of asyncKept()
        static *HttpCancellableFuture kept;
    }

    static int request(HttpClientConnectionManager mgr, string url, string path) {
        return mgr.request(url, "GET", path).status_code;
    }

    #! Returns the size of a body that is read as it is received
    static int stream(HttpClientConnectionManager mgr, string url, string path) {
        HttpClientResponseStream s = mgr.openStream(url + path);
        int size = 0;
        while (*binary chunk = s.read()) {
            size += chunk.size();
        }
        return size;
    }

    static int async(HttpClientConnectionManager mgr, string url, string path) {
        return mgr.requestAsync(url, "GET", path).get().status_code;
    }

    #! as async(); the Future is kept for the test
    static int asyncKept(HttpClientConnectionManager mgr, string url, string path) {
        SharedRequests::kept = mgr.requestAsync(url, "GET", path);
        return SharedRequests::kept.get().status_code;
    }

    static bool rest(RestClientIo::RestClientIo client, string path) {
        return client.restGet(path).body.ok;
    }

    static bool restAsync(RestClientIo::RestClientIo client, string path) {
        return client.restGetAsync(path).get().body.ok;
    }
}

/** What a shared client keeps belongs to its owner, not to the caller whose request needed it first (qore#9806): when
    a restricted caller is interrupted, its own request ends, and the other users of the client are not affected
*/
public class HttpClientIoSharedOwnerBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        HttpServer server;
        SharedOwnerHandler handler();
        list<HttpClientConnectionManager> managers = ();
        list<Relay> relays = ();
        list<RefusedQuicPort::RefusedUdpPort> udp_guards = ();
        #! the port of the plain listener and of the TLS listener, which also receives HTTP/3
        int http_port;
        int tls_port;
        int seq = 0;

        #! an interrupted request must end long before its own timeouts
        const EndMs = 20000;
        const TimeoutMs = 60000;
        #! ends the HTTP/3 candidate of a race whose other candidates are denied, before the request ends
        const PolicyConnectMs = 5000;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        list<string> protocols = ("h1", "h2");
        if (Option::HAVE_HTTP3) {
            protocols += ("h3", "auto");
        }
        # a method adds the cases of a protocol: a closure in a loop would run with the last value of its variable
        map addCases($1), protocols;
        map addConnectCases($1), ("h1", "h2");
        addPartCase(4, "a REST client", \restClient());
        addPartCase(4, "the connection limit and the waiting requests", \connectionLimit());
        addPartCase(4, "an owner that a sandbox governs", \governedOwner());
        addPartCase(4, "a caller that a trusted sandbox governs", \trustedCaller());
        addPartCase(4, "the network policy of the caller", \networkPolicy());
        addPartCase(4, "the file system policy of the caller", \filesystemPolicy());
        if (Option::HAVE_HTTP3) {
            addPartCase(4, "a race of protocols that several callers wait for", \raceJoined());
            addPartCase(4, "a race of protocols that goes on in the background", \raceInBackground());
            addPartCase(4, "the policy of a caller that may only use UDP", \raceUdpOnly());
            addPartCase(4, "the policy changes before HTTP/2 starts", \racePolicyHttp2());
            addPartCase(4, "the policy changes while HTTP/2 may start", \racePolicyHttp2Changed());
            addPartCase(4, "the policy changes before HTTP/1.1 starts", \racePolicyHttp1());
        }
        set_return_value(main());
    }

    private addCases(string p) {
        addPartCase(4, p + ": interrupted after its request", sub () { afterRequest(p, SharedRequests::Call, 200); });
        addPartCase(4, p + ": interrupted after an asynchronous request",
            sub () { afterRequest(p, SharedRequests::CallAsync, 200); });
        addPartCase(4, p + ": interrupted after a streamed request",
            sub () { afterRequest(p, SharedRequests::CallStream, 300000, "large"); });
        addPartCase(4, p + ": a client lent without a capability",
            sub () { afterRequest(p, \SharedRequests::request(), 200); });
        addPartCase(4, p + ": interrupted while it waits for the answer", sub () { duringAnswer(p); });
        addPartCase(1, p + ": interrupted at each check of a request",
            sub () { atEachCheck(p, SharedRequests::Call, 200, "now"); });
        addPartCase(2, p + ": interrupted at each check of an asynchronous request",
            sub () { atEachCheck(p, SharedRequests::CallAsyncKept, 200, "now"); });
        addPartCase(3, p + ": interrupted at each check of a streamed request",
            sub () { atEachCheck(p, SharedRequests::CallStream, 300000, "large"); });
        if (p != "h1") {
            addPartCase(4, p + ": several callers share the connection", sub () { sharedConnection(p); });
        }
    }

    private addConnectCases(string p) {
        addPartCase(4, p + ": a connection that is opened again", sub () { reopened(p); });
        addPartCase(4, p + ": interrupted while it opens the connection", sub () { duringConnect(p); });
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        server = new HttpServer(<HttpServerOptionInfo>{"logger": new Logger("shared-owner",
            LoggerLevel::getLevelInfo())});
        server.setDefaultHandler("test", handler);
        http_port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        tls_port = server.addListener(<HttpListenerOptionInfo>{
            "node": "127.0.0.1",
            "service": 0,
            "cert": new SSLCertificate(TestCertificates::CertPem),
            "key": new SSLPrivateKey(TestCertificates::KeyPem),
        }).port;
        server.waitForAsyncIo();
    }

    globalTearDown() {
        handler.stop();
        map $1.stop(), relays;
        map $1.closeAll(), managers;
        map $1.close(), udp_guards;
        if (server) {
            server.stop();
        }
    }

    #! The first request comes from a restricted caller, which is interrupted afterwards
    private afterRequest(string protocol, code call, int expected, string kind = "now") {
        HttpClientConnectionManager mgr = getManager(protocol);
        string url = getUrl(protocol);
        string path = nextPath(kind);
        # without a capability, the network policy of the caller applies
        RestrictedCaller a("domain-a", True);
        assertEq(expected, a.run(auto sub () { return call(mgr, url, path); }));
        a.manager.requestInterrupt();
        # the other users of the client go on, in the connection that the first request opened
        for (int i = 0; i < 3; ++i) {
            assertEq(expected, call(mgr, url, path), "owner " + i);
        }
        RestrictedCaller b("domain-b", True);
        assertEq(expected, b.run(auto sub () { return call(mgr, url, path); }), "another restricted caller");
        assertEq(1, mgr.getStats().total_connections, "one connection serves all callers");
        # the interrupted caller is still refused
        assertThrows("PROGRAM-INTERRUPTED", \a.run(), auto sub () { return call(mgr, url, path); });
        a.manager.clearInterrupt();
        assertEq(expected, a.run(auto sub () { return call(mgr, url, path); }), "after the interrupt was cleared");
    }

    #! The caller is interrupted while the server has not answered yet
    private duringAnswer(string protocol) {
        HttpClientConnectionManager mgr = getManager(protocol);
        string url = getUrl(protocol);
        string path = nextPath("hold");
        on_exit handler.release(path);
        RestrictedCaller a("domain-a");
        a.start(auto sub () { return SharedRequests::Call(mgr, url, path); });
        handler.waitFor(path);
        int start = clock_getmillis();
        a.manager.requestInterrupt();
        assertEq("PROGRAM-INTERRUPTED", a.getResult());
        assertLt(EndMs, clock_getmillis() - start, "the request ended at once");
        # the answer is still held
        string now = nextPath("now");
        for (int i = 0; i < 3; ++i) {
            assertEq(200, SharedRequests::Call(mgr, url, now), "owner " + i);
        }
        RestrictedCaller b("domain-b");
        assertEq(200, b.run(auto sub () { return SharedRequests::Call(mgr, url, now); }));
    }

    #! The caller is interrupted at each point where its request can end, one after the other
    /** Wherever that is, its request must not keep a stream of a connection of the client: the client has only one
        connection with one stream, and a request that needs it would get an error
    */
    private atEachCheck(string protocol, code call, int expected, string kind) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library");
        }
        string url = getUrl(protocol);
        string path = nextPath(kind);
        hash<auto> opts = {"max_connections_per_host": 1, "max_streams_per_connection": 1};
        foreach bool pooled in ((False, True)) {
            list<string> failures = ();
            int interrupted = 0;
            # the number of checks differs between two requests, as it depends on what they find ready
            int finished = 0;
            for (int check = 1; finished < 3; ++check) {
                HttpClientConnectionManager mgr = getManager(protocol, opts);
                if (pooled) {
                    call(mgr, url, path);
                }
                RestrictedCaller a("domain-a", True);
                call_function("dbg_sandbox_interrupt_at_check", a.manager, check);
                string result;
                try {
                    result = a.run(auto sub () { return call(mgr, url, path); }).toString();
                } catch (hash<ExceptionInfo> ex) {
                    result = ex.err;
                }
                call_function("dbg_sandbox_interrupt_at_check", a.manager, 0);
                if (a.manager.isInterruptRequested()) {
                    ++interrupted;
                } else {
                    ++finished;
                }
                if (result != "PROGRAM-INTERRUPTED" && result != expected.toString()) {
                    failures += sprintf("check %d: %s", check, result);
                }
                # an asynchronous request goes on when its caller is interrupted, as others can have its Future; the
                # Future was made for the caller, so the interrupt would also end the wait for it here, with the request
                # still on the connection
                if (*HttpCancellableFuture f = remove SharedRequests::kept) {
                    a.manager.clearInterrupt();
                    try {
                        f.get(TimeoutMs);
                    } catch (hash<ExceptionInfo> ex) {
                    }
                }
                for (int i = 0; i < 2; ++i) {
                    try {
                        call(mgr, url, path);
                    } catch (hash<ExceptionInfo> ex) {
                        failures += sprintf("check %d: owner %d: %s: %s", check, i, ex.err, ex.desc);
                    }
                }
                if (int active = mgr.getStats().total_active_streams) {
                    failures += sprintf("check %d: %d active streams", check, active);
                }
                mgr.closeAll();
            }
            assertEq((), failures, sprintf("pooled: %y", pooled));
            assertGt(10, interrupted, sprintf("pooled: %y", pooled));
        }
    }

    #! The requests of others in the connection that the interrupted caller opened go on
    private sharedConnection(string protocol) {
        HttpClientConnectionManager mgr = getManager(protocol);
        string url = getUrl(protocol);
        string path = nextPath("hold");
        on_exit handler.release(path);
        RestrictedCaller a("domain-a");
        # the restricted caller opens the connection
        assertEq(200, a.run(auto sub () { return SharedRequests::Call(mgr, url, nextPath("now")); }));
        a.start(auto sub () { return SharedRequests::Call(mgr, url, path); });
        handler.waitFor(path, 1);
        RestrictedCaller b("domain-b");
        b.start(auto sub () { return SharedRequests::Call(mgr, url, path); });
        handler.waitFor(path, 2);
        Queue q();
        background sub () {
            try {
                q.push(SharedRequests::Call(mgr, url, path));
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err);
            }
        }();
        handler.waitFor(path, 3);
        assertEq(1, mgr.getStats().total_connections);
        a.manager.requestInterrupt();
        assertEq("PROGRAM-INTERRUPTED", a.getResult());
        handler.release(path);
        assertEq(200, b.getResult(), "the request of the other restricted caller");
        assertEq(200, q.get(60s), "the request of the owner");
        assertEq(1, mgr.getStats().total_connections);
        assertEq(200, SharedRequests::Call(mgr, url, nextPath("now")));
    }

    #! The connection was closed, and the restricted caller's request opens it again
    private reopened(string protocol) {
        HttpClientConnectionManager mgr = getManager(protocol);
        Relay relay = getRelay(protocol);
        string url = getUrl(protocol, relay.getPort());
        string path = nextPath("now");
        assertEq(200, SharedRequests::Call(mgr, url, path), "opened by the owner");
        relay.drop();
        RestrictedCaller a("domain-a");
        # a request can still find the connection open; it is then sent again or fails, and the next one opens another
        list<string> errors = ();
        for (int i = 0; i < 3 && relay.getAccepted() < 2; ++i) {
            try {
                a.run(auto sub () { return SharedRequests::Call(mgr, url, path); });
            } catch (hash<ExceptionInfo> ex) {
                errors += ex.err + ": " + ex.desc;
            }
        }
        assertEq(2, relay.getAccepted(), sprintf("opened again by the restricted caller: %y", errors));
        a.manager.requestInterrupt();
        for (int i = 0; i < 3; ++i) {
            assertEq(200, SharedRequests::Call(mgr, url, path), "owner " + i);
        }
        assertEq(2, relay.getAccepted());
    }

    #! The caller is interrupted while its request opens the connection
    private duringConnect(string protocol) {
        HttpClientConnectionManager mgr = getManager(protocol);
        Relay relay = getRelay(protocol);
        string url = getUrl(protocol, relay.getPort());
        string path = nextPath("now");
        relay.closeGate();
        on_exit relay.openGate();
        RestrictedCaller a("domain-a");
        a.start(auto sub () { return SharedRequests::Call(mgr, url, path); });
        relay.waitForAccepted(1);
        # another user of the client waits for a connection meanwhile
        Queue q();
        background sub () {
            try {
                q.push(SharedRequests::Call(mgr, url, path));
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err);
            }
        }();
        int start = clock_getmillis();
        a.manager.requestInterrupt();
        assertEq("PROGRAM-INTERRUPTED", a.getResult());
        assertLt(EndMs, clock_getmillis() - start, "the request ended at once");
        assertTrue(q.empty(), "the gate is closed");
        relay.openGate();
        assertEq(200, q.get(60s), "the request of the owner");
        for (int i = 0; i < 3; ++i) {
            assertEq(200, SharedRequests::Call(mgr, url, path), "owner " + i);
        }
        RestrictedCaller b("domain-b");
        assertEq(200, b.run(auto sub () { return SharedRequests::Call(mgr, url, path); }));
    }

    private restClient() {
        foreach code call in ((SharedRequests::CallRest, SharedRequests::CallRestAsync)) {
            RestClientIo::RestClientIo client({
                "url": getUrl("h1"),
                "data": "json",
                "timeout": TimeoutMs,
                "connect_timeout": TimeoutMs,
            });
            RestrictedCaller a("domain-a");
            assertTrue(a.run(auto sub () { return call(client, "/now"); }));
            a.manager.requestInterrupt();
            for (int i = 0; i < 3; ++i) {
                assertTrue(call(client, "/now"), "owner " + i);
            }
            RestrictedCaller b("domain-b");
            assertTrue(b.run(auto sub () { return call(client, "/now"); }));
        }
    }

    #! An interrupted request gives its place back to the requests that wait for one
    private connectionLimit() {
        HttpClientConnectionManager mgr = getManager("h1", {"max_connections_per_host": 1});
        Relay relay = getRelay("h1");
        string url = getUrl("h1", relay.getPort());
        string path = nextPath("now");
        relay.closeGate();
        on_exit relay.openGate();
        RestrictedCaller a("domain-a");
        a.start(auto sub () { return SharedRequests::Call(mgr, url, path); });
        relay.waitForAccepted(1);
        a.manager.requestInterrupt();
        assertEq("PROGRAM-INTERRUPTED", a.getResult());
        relay.openGate();
        for (int i = 0; i < 3; ++i) {
            assertEq(200, SharedRequests::Call(mgr, url, path), "owner " + i);
        }
        assertEq(1, mgr.getStats().total_connections);
    }

    #! What the client of a sandboxed owner keeps stays under the sandbox of the owner
    private governedOwner() {
        checkGovernedOwner(sub (SandboxManager manager) { manager.setNetworkDefaultPolicy(True); }, "restricted");
        checkGovernedOwner(\setTrusted(), "trusted");
    }

    private checkGovernedOwner(code setup, string what) {
        string url = getUrl("h1");
        string path = nextPath("now");
        SandboxManager manager();
        setup(manager);
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        p.setSandboxManager(manager);
        p.parse("%requires HttpClientIo
            our HttpClientConnectionManager mgr;
            sub init() {
                mgr = new HttpClientConnectionManager(<HttpClientConnectionManagerOptions>{'protocol': 'h1'});
            }
            int sub request(string url, string path) { return mgr.request(url, 'GET', path).status_code; }
            bool sub owned(string url) {
                HttpClientConnection conn = mgr.leaseConnection(url);
                on_exit { mgr.releaseConnection(conn); }
                return SandboxManager::isObjectOwnedByCaller(conn) && SandboxManager::isGovernedObject(conn);
            }
            sub close() { mgr.closeAll(); }", "governed owner");
        p.callFunction("init");
        on_exit {
            manager.clearInterrupt();
            p.callFunction("close");
        }
        assertEq(200, p.callFunction("request", url, path));
        # the connections belong to the sandbox as the manager does, and it governs what they do
        assertTrue(p.callFunction("owned", url), what);
        manager.requestInterrupt();
        assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("request", url, path));
        manager.clearInterrupt();
        assertEq(200, p.callFunction("request", url, path));
    }

    #! A trusted sandbox does not restrict its code, but its interrupts end what belongs to it
    private trustedCaller() {
        foreach string protocol in (Option::HAVE_HTTP3 ? ("h1", "h2", "h3", "auto") : ("h1", "h2")) {
            foreach code call in ((\SharedRequests::request(), \SharedRequests::async())) {
                HttpClientConnectionManager mgr = getManager(protocol);
                string url = getUrl(protocol);
                string path = nextPath("now");
                SandboxManager manager();
                setTrusted(manager);
                Program p = getPolicyProgram(manager);
                assertTrue(p.callFunction("run", bool sub () { return SandboxManager::createsSharedObjects(); }),
                    "the sandbox does not restrict its code");
                assertEq(200, p.callFunction("run", auto sub () { return call(mgr, url, path); }), protocol);
                int connections = mgr.getStats().total_connections;
                manager.requestInterrupt();
                assertEq(200, call(mgr, url, path), protocol);
                assertEq(connections, mgr.getStats().total_connections, protocol);
            }
        }
    }

    private setTrusted(SandboxManager manager) {
        manager.setUncontrolledApiPolicy(True);
        manager.setRawDatasourcePolicy(True);
        manager.setNetworkDefaultPolicy(True);
        manager.setFilesystemDefaultPolicy(True);
    }

    #! The CA certificates of a manager are read only for a caller that may read them
    private filesystemPolicy() {
        TmpDir dir();
        string ca = dir.path + "/ca.pem";
        File f();
        f.open2(ca, O_CREAT | O_WRONLY);
        f.write(TestCertificates::CertPem);
        f.close();
        foreach string protocol in (Option::HAVE_HTTP3 ? ("h1", "h2", "h3") : ("h1", "h2")) {
            foreach code call in ((\SharedRequests::request(), \SharedRequests::async())) {
                # an HTTPS server for each protocol
                HttpClientConnectionManager mgr = getManager(protocol, {"ssl_ca_file": ca});
                string url = getUrl("h2");
                string path = nextPath("now");
                SandboxManager manager();
                manager.setNetworkDefaultPolicy(True);
                manager.setFilesystemDefaultPolicy(True);
                manager.addFilesystemDeniedPath(ca);
                Program p = getPolicyProgram(manager);
                assertThrows("FILESYSTEM-ACCESS-DENIED", \p.callFunction(), ("run",
                    auto sub () { return call(mgr, url, path); }), protocol);
                assertEq(0, mgr.getStats().total_connections, protocol);
                assertEq(200, call(mgr, url, path), protocol);
            }
        }
    }

    #! A connection that belongs to the owner is still made only to an address that the caller may connect to
    private networkPolicy() {
        foreach string protocol in (Option::HAVE_HTTP3 ? ("h1", "h2", "h3", "auto") : ("h1", "h2")) {
            foreach code call in ((\SharedRequests::request(), \SharedRequests::async())) {
                HttpClientConnectionManager mgr = getManager(protocol);
                string url = getUrl(protocol);
                string path = nextPath("now");
                SandboxManager manager();
                manager.setNetworkDefaultPolicy(True);
                manager.addNetworkDeniedIPRange("127.0.0.0/8");
                Program p(PO_NEW_STYLE);
                p.setSandboxManager(manager);
                p.parse("auto sub run(code c) { return c(); }", "denied");
                assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
                    auto sub () { return call(mgr, url, path); }), protocol);
                # the owner's requests are not affected
                assertEq(200, call(mgr, url, path), protocol);
                # nor is the connection that the owner opened given to the caller
                assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
                    auto sub () { return call(mgr, url, path); }), protocol);
            }
        }
    }

    #! A race whose HTTP/3 candidate either stays silent (default) or is refused immediately via Version Negotiation
    #! while holding the UDP port so no other process can take it (qore#9971)
    private hash<auto> getRace(int target_port, *hash<auto> opts, bool refuse_udp = False) {
        Relay relay;
        *Socket udp;
        *RefusedQuicPort::RefusedUdpPort udp_guard;
        # another process can have the UDP port with the number of the TCP port that the relay got
        for (int i = 0; ; ++i) {
            relay = new Relay(target_port);
            relays += relay;
            try {
                if (refuse_udp) {
                    udp_guard = new RefusedQuicPort::RefusedUdpPort("127.0.0.1", relay.getPort(), AF_INET);
                    udp_guards += udp_guard;
                } else {
                    udp = new Socket();
                    udp.bindINET("127.0.0.1", relay.getPort(), False, AF_INET, SOCK_DGRAM);
                }
                break;
            } catch (hash<ExceptionInfo> ex) {
                if (i == 20) {
                    rethrow;
                }
            }
        }
        return {
            "mgr": getManager("auto", opts),
            "relay": relay,
            "udp": udp,
            "udp_guard": udp_guard,
            "url": getUrl("auto", relay.getPort()),
        };
    }

    #! The caller that started a race is interrupted: the race goes on for the other callers that wait for it
    private raceJoined() {
        # before HTTP/2 starts, and while it connects
        foreach bool early in ((True, False)) {
            hash<auto> race = getRace(tls_port);
            race.relay.closeGate();
            on_exit race.relay.openGate();
            string path = nextPath("now");
            RestrictedCaller a("domain-a");
            code start = SandboxManager::createSystemPolicyCall(auto sub () {
                return race.mgr.requestAsync(race.url, "GET", path);
            });
            Queue q();
            auto f = a.run(auto sub () { return start(); });
            if (early) {
                a.manager.requestInterrupt();
            }
            code owner = sub () {
                try {
                    q.push(SharedRequests::CallAsync(race.mgr, race.url, path));
                } catch (hash<ExceptionInfo> ex) {
                    q.push(ex.err + ": " + ex.desc);
                }
            };
            background owner();
            race.relay.waitForAccepted(1);
            a.manager.requestInterrupt();
            race.relay.openGate();
            assertEq(200, q.get(60s), "interrupted early: " + early);
            assertEq(200, SharedRequests::Call(race.mgr, race.url, path));
            assertEq(1, race.relay.getAccepted());
            assertEq(1, race.mgr.getStats().total_connections);
        }
    }

    #! The deadline of a restricted request ends before its race, which goes on; then the caller is interrupted
    private raceInBackground() {
        hash<auto> race = getRace(tls_port);
        race.relay.closeGate();
        on_exit race.relay.openGate();
        string path = nextPath("now");
        RestrictedCaller a("domain-a");
        code call = SandboxManager::createSystemPolicyCall(auto sub () {
            return race.mgr.request(race.url, "GET", path, NOTHING, NOTHING, 1s);
        });
        assertThrows("HTTPCLIENT-TIMEOUT", \a.run(), auto sub () { return call(); });
        a.manager.requestInterrupt();
        race.relay.openGate();
        # the winner of the race serves the owner
        assertEq(200, SharedRequests::Call(race.mgr, race.url, path));
        assertEq(1, race.relay.getAccepted());
        assertEq(1, race.mgr.getStats().total_connections);
    }

    private Program getPolicyProgram(SandboxManager manager) {
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(manager);
        p.parse("auto sub run(code c) { return c(); }", "policy");
        return p;
    }

    #! The later candidates of a race, which start in a thread of the manager, have the policy of the caller too
    private raceUdpOnly() {
        foreach hash<auto> i in (({"call": \SharedRequests::request()}, {"call": \SharedRequests::async()},
                {"call": \SharedRequests::request(), "build": True},
                {"call": \SharedRequests::async(), "build": True})) {
            code call = i.call;
            # use TimeoutMs so the owner's TCP/TLS handshake below cannot time out under load, and hold the UDP port
            # with RefusedUdpPort so HTTP/3 settles immediately via Version Negotiation without waiting on a timer
            # and without releasing the UDP port (qore#9971)
            hash<auto> race = getRace(tls_port, NOTHING, True);
            on_exit race.mgr.closeAll();
            on_exit race.udp_guard.close();
            string path = nextPath("now");
            SandboxManager manager();
            manager.setNetworkDefaultPolicy(False);
            manager.addNetworkAllowedHost("127.0.0.1");
            manager.addNetworkAllowedPort(race.relay.getPort(), QSEC_NET_UDP);
            Program p = getPolicyProgram(manager);
            code request = auto sub () { return call(race.mgr, race.url, path); };
            if (i.build) {
                # code of the host makes the request for the caller with the policy of the caller
                request = SandboxManager::createTrustedBuildCall(request, True);
            }
            assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run", request));
            assertEq(0, race.relay.getAccepted(), "no TCP connection was made");
            assertEq(0, race.mgr.getStats().total_connections);
            # the owner can connect
            assertEq(200, call(race.mgr, race.url, path));
            assertEq(1, race.relay.getAccepted());
        }
    }

    private racePolicyHttp2() {
        # HappyEyeballsStaggerMs is a fixed client-side timer that no server event can delay without either
        # completing or failing HTTP/3 early, so only the debug race-step hook can guarantee that the policy changes
        # before the next step starts HTTP/2; racePolicyHttp2Changed() below checks the final state in every build
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to hold the race before HTTP/2 starts");
        }
        hash<auto> race = getRace(tls_port, {"connect_timeout": PolicyConnectMs});
        SandboxManager manager();
        manager.setNetworkDefaultPolicy(True);
        Program p = getPolicyProgram(manager);
        bool policy_changed = False;
        # closeAll() drains in-flight race steps before locals are destroyed, also on early failure
        on_exit race.mgr.closeAll();
        on_exit setStepHook();
        string path = nextPath("now");
        string race_key = HttpClientConnectionManager::getPoolKey(parse_url(race.url));
        # mutate the policy directly inside the non-blocking "step" hook (which runs under async_race_lock) instead of
        # waiting on a Counter from the main thread, avoiding any AB-BA deadlock with heWatchAsyncRaceIntern()
        setStepHook(nothing sub (string key, string point) {
            if (key == race_key && point == "step" && !policy_changed) {
                policy_changed = True;
                manager.addNetworkDeniedIPRange("127.0.0.0/8");
            }
        });
        auto f = p.callFunction("run", auto sub () { return race.mgr.requestAsync(race.url, "GET", path); });
        assertThrows("NETWORK-ACCESS-DENIED", \f.get());
        assertTrue(policy_changed, "policy changed before HTTP/2 started");
        assertEq(0, race.relay.getAccepted(), "no TCP connection was made");
        assertEq(0, race.mgr.getStats().total_usable_connections, "no usable connection was pooled");
    }

    #! The policy changes concurrently with the HTTP/3 head start: whether HTTP/2 was denied before connecting,
    #! connected before the policy changed and was denied on acquisition, or served the first request before the
    #! change, the caller is denied afterwards and the owner still gets a single pooled connection
    private racePolicyHttp2Changed() {
        # use TimeoutMs so a slow TLS handshake under load cannot time out (qore#9971), and RefusedUdpPort so HTTP/3
        # settles immediately via Version Negotiation without waiting on a timer or releasing the UDP port
        hash<auto> race = getRace(tls_port, NOTHING, True);
        on_exit race.udp_guard.close();
        on_exit race.mgr.closeAll();
        string path = nextPath("now");
        SandboxManager manager();
        manager.setNetworkDefaultPolicy(True);
        Program p = getPolicyProgram(manager);
        auto f = p.callFunction("run", auto sub () { return race.mgr.requestAsync(race.url, "GET", path); });
        manager.addNetworkDeniedIPRange("127.0.0.0/8");
        bool denied = False;
        try {
            hash<auto> res = f.get();
            assertEq(200, res.status_code, "if HTTP/2 ran before the policy changed, the request succeeded");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("NETWORK-ACCESS-DENIED", ex.err, "otherwise the changed policy refused the request");
            denied = True;
        }
        int accepted = race.relay.getAccepted();
        if (denied) {
            assertTrue(accepted == 0 || accepted == 1, "at most one TCP connection was made");
        } else {
            assertEq(1, accepted, "one TCP connection served the request");
        }
        # a refused connection is closed before the error is reported and leaves the pool asynchronously afterwards,
        # so compare against total_usable_connections
        assertEq(accepted, race.mgr.getStats().total_usable_connections, "usable pooled count matches the outcome");
        # in every order, the caller is denied afterwards without opening another connection
        assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
            auto sub () { return SharedRequests::request(race.mgr, race.url, path); }));
        assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
            auto sub () { return SharedRequests::async(race.mgr, race.url, path); }));
        assertEq(accepted, race.relay.getAccepted(), "denied caller opens no new connection");
        # the owner is not affected and uses one connection in total (new if denied before connect, reused otherwise)
        assertEq(200, SharedRequests::Call(race.mgr, race.url, path));
        assertEq(1, race.relay.getAccepted(), "one connection serves the owner");
        assertEq(1, race.mgr.getStats().total_usable_connections, "one usable connection is pooled");
        # and the caller is still denied with that pooled connection open
        assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
            auto sub () { return SharedRequests::request(race.mgr, race.url, path); }));
    }

    private setStepHook(*code hook) {
        call_static_method("HttpClientIo::HttpClientConnectionManager", "dbgSetAsyncRaceStepHook", hook);
    }

    private racePolicyHttp1() {
        foreach bool async in ((True, False)) {
            # the server refuses HTTP/2 in the TLS handshake, then the race starts HTTP/1.1
            GatedHttp1Server http1(TimeoutMs);
            on_exit http1.stop();
            http1.open();
            # use the full TimeoutMs so a slow TLS handshake after openGate() cannot time out before HTTP/2 is
            # refused via ALPN and HTTP/1.1 starts (qore#9971); RefusedUdpPort holds the UDP port continuously and
            # answers QUIC with Version Negotiation immediately instead of waiting for TimeoutMs or releasing the port
            hash<auto> race = getRace(parse_url(http1.getUrl()).port, NOTHING, True);
            on_exit race.mgr.closeAll();
            on_exit race.udp_guard.close();
            race.relay.closeGate();
            on_exit race.relay.openGate();
            string path = nextPath("now");
            SandboxManager manager();
            manager.setNetworkDefaultPolicy(True);
            Program p = getPolicyProgram(manager);
            auto f;
            if (async) {
                f = p.callFunction("run", auto sub () { return race.mgr.requestAsync(race.url, "GET", path); });
            } else {
                assertThrows("HTTPCLIENT-TIMEOUT", \p.callFunction(), ("run",
                    auto sub () { return race.mgr.request(race.url, "GET", path, NOTHING, NOTHING, 1s); }));
            }
            race.relay.waitForAccepted(1);
            manager.addNetworkDeniedIPRange("127.0.0.0/8");
            race.relay.openGate();
            if (async) {
                assertThrows("NETWORK-ACCESS-DENIED", \f.get());
            } else {
                # this request waits for the end of the race that goes on in the background
                assertThrows("NETWORK-ACCESS-DENIED", \p.callFunction(), ("run",
                    auto sub () { return race.mgr.request(race.url, "GET", path); }));
            }
            assertEq(1, race.relay.getAccepted(), "HTTP/1.1 did not connect");
            # a refused connection is closed before the error is reported, and leaves the pool right after it
            assertEq(0, race.mgr.getStats().total_usable_connections, "nothing was pooled");
            # the connection that serves the owner is another one, of the owner's own request
            assertEq(200, SharedRequests::Call(race.mgr, race.url, path));
            assertEq(2, race.relay.getAccepted(), "one connection of the owner");
        }
    }

    private HttpClientConnectionManager getManager(string protocol, *hash<auto> opts) {
        HttpClientConnectionManager mgr(cast<hash<HttpClientConnectionManagerOptions>>({
            "protocol": protocol,
            "enable_http3": protocol == "h3" || protocol == "auto",
            "accept_all_certs": True,
            "connect_timeout": TimeoutMs,
            "request_timeout": TimeoutMs,
        } + opts));
        managers += mgr;
        return mgr;
    }

    private Relay getRelay(string protocol) {
        Relay relay(tls_port);
        relays += relay;
        return relay;
    }

    private string getUrl(string protocol, *int port) {
        return protocol == "h1" && !port
            ? sprintf("http://127.0.0.1:%d", http_port)
            : sprintf("https://127.0.0.1:%d", port ?? tls_port);
    }

    private string nextPath(string kind) {
        return sprintf("/%s-%d", kind, ++seq);
    }
}
