# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

#! An HTTP proxy for tests: tunnels CONNECT requests and forwards plain HTTP requests
/** Records the request line and the Proxy-Authorization header of every request it receives (with the number of the
    Proxy-Authorization fields: \c proxy_auth_count), and can require
    credentials, answering requests without them with 407.  With a certificate, it is an HTTPS proxy: clients connect
    to it with TLS.

    Include it with %include; the including test must require Util and TestConnectionCount.
*/
class TestConnectProxy {
    public {
        #! the requests received: request line, proxy authorization, and whether the client used TLS, in the order
        #! received
        list<hash<auto>> requests = ();
    }

    private {
        Socket listener();
        bool child_client;
        int port;
        #! the Proxy-Authorization value that is required, if any
        *string required_auth;
        #! the certificate and key of an HTTPS proxy
        *SSLCertificate cert;
        *SSLPrivateKey key;
        #! the addresses of target host names that cannot be resolved, such as a name in a test certificate
        *hash<string, string> host_map;
        bool request_client_certificate;
        bool quit;
        Counter threads();
        Mutex m();
        #! the data sent in answer to a CONNECT request, one send() each; see setConnectResponse()
        list<string> connect_response = ("HTTP/1.1 200 Connection established\r\n\r\n",);
        #! True if the tunnel is made after the response to CONNECT
        bool connect_tunnel = True;
    }

    #! Creates the proxy and starts listening on a free port of 127.0.0.1
    /** @param required_auth the Proxy-Authorization value that is required, if any
        @param cert the certificate of an HTTPS proxy; clients then connect to the proxy with TLS
        @param key the private key of \a cert
        @param host_map the addresses to connect to for target host names, such as a name in a test certificate
        @param child_client the test starts its client in a separate process (qget)
        @param request_client_certificate request an optional client certificate and record its presence
    */
    constructor(*string required_auth, *SSLCertificate cert, *SSLPrivateKey key, *hash<string, string> host_map,
            bool request_client_certificate = False, bool child_client = False) {
        self.child_client = child_client;
        self.required_auth = required_auth;
        self.cert = cert;
        self.key = key;
        self.host_map = host_map;
        self.request_client_certificate = request_client_certificate;
        listener.bindINET("127.0.0.1", "0", True);
        listener.listen();
        port = listener.getSocketInfo().port;
        threads.inc();
        background acceptLoop();
    }

    #! Returns the port of the proxy
    int getPort() {
        return port;
    }

    #! Returns True while the proxy's listening socket is open (until shutdown())
    bool isListening() {
        return listener.isOpen();
    }

    #! Sets the answer to the CONNECT requests received from now on
    /** @param response the data sent, each string with a send() of its own (ex: interim responses before the final
        one)
        @param tunnel True if the tunnel to the target is made after the response; False if the connection is closed
        after it
    */
    setConnectResponse(list<string> response, bool tunnel) {
        AutoLock al(m);
        connect_response = response;
        connect_tunnel = tunnel;
    }

    #! Returns a copy of the requests received
    list<hash<auto>> getRequests() {
        AutoLock al(m);
        return requests;
    }

    #! Stops the proxy and waits for its threads
    shutdown() {
        quit = True;
        # Closing the listener cancels an accept already in progress. Readiness
        # is only a snapshot: a pending connection can disappear before accept.
        listener.close();
        threads.waitForZero();
    }

    private acceptLoop() {
        on_exit threads.dec();
        while (!quit) {
            *Socket s;
            try {
                s = listener.accept();
            } catch (hash<ExceptionInfo> ex) {
                if (quit && (ex.err == "SOCKET-CLOSED" || ex.err == "SOCKET-NOT-OPEN")) {
                    return;
                }
                throw ex;
            }
            if (s && (child_client || !TestConnectionCount::rejectForeign(s))) {
                threads.inc();
                background serve(s);
            }
        }
    }

    #! Reads the request head; returns the request line and the headers
    private *hash<auto> readHead(Socket s) {
        string head;
        while (head !~ /\r\n\r\n/) {
            if (quit) {
                return;
            }
            if (!s.isDataAvailable(50ms)) {
                continue;
            }
            *binary b = s.recvBinary(-1, 1s);
            if (!b) {
                return;
            }
            head += b.toString();
        }
        list<string> lines = (head =~ x/^(.*?)\r\n\r\n/s)[0].split("\r\n");
        hash<auto> hdr;
        # the Proxy-Authorization fields, in any case
        int proxy_auth_count = 0;
        foreach string line in (lines[1..]) {
            if (line =~ /^proxy-authorization:/i) {
                ++proxy_auth_count;
            }
            (*string k, *string v) = (line =~ x/^([^:]+):\s*(.*)$/);
            if (k) {
                hdr{k.lwr()} = v;
            }
        }
        return {
            "line": lines[0],
            "hdr": hdr,
            "proxy_auth_count": proxy_auth_count,
            "rest": (head =~ x/^.*?\r\n\r\n(.*)$/s)[0] ?? "",
        };
    }

    private serve(Socket s) {
        on_exit {
            s.close();
            threads.dec();
        }
        if (cert) {
            try {
                s.setCertificate(cert);
                s.setPrivateKey(key);
                if (request_client_certificate) {
                    s.setSslVerifyMode(SSL_VERIFY_PEER);
                    s.acceptAllCertificates();
                    s.captureRemoteCertificates();
                }
                s.upgradeServerToSSL(10s);
            } catch (hash<ExceptionInfo> ex) {
                # the client failed the TLS handshake
                return;
            }
        }
        *hash<auto> req;
        try {
            req = readHead(s);
        } catch (hash<ExceptionInfo> ex) {
            # the client closed the connection
            return;
        }
        if (!req) {
            return;
        }
        hash<auto> entry = {
            "line": req.line,
            "proxy-authorization": req.hdr."proxy-authorization",
            "proxy_auth_count": req.proxy_auth_count,
            "ssl": s.isSecure(),
        };
        if (request_client_certificate) {
            entry.client_cert_present = exists s.getRemoteCertificate();
        }
        {
            AutoLock al(m);
            requests += entry;
        }
        if (required_auth && req.hdr."proxy-authorization" != required_auth) {
            s.send("HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
                "Content-Length: 0\r\n\r\n");
            return;
        }
        *list<*string> m = (req.line =~ x/^CONNECT ([^:]+):([0-9]+) /);
        if (m) {
            list<string> response;
            bool tunnel;
            {
                AutoLock al(self.m);
                response = connect_response;
                tunnel = connect_tunnel;
            }
            if (!tunnel) {
                try {
                    map s.send($1), response;
                } catch (hash<ExceptionInfo> ex) {
                    # the client closed the connection
                }
                return;
            }
            Socket target();
            target.connectINET(host_map{m[0]} ?? m[0], m[1].toInt(), 5s);
            map s.send($1), response;
            relay(s, target);
            return;
        }
        # a plain HTTP request with an absolute URL
        m = (req.line =~ x/^([A-Z]+) http:\/\/([^\/:]+):([0-9]+)(\/[^ ]*) (.*)$/);
        if (!m) {
            s.send("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        Socket target();
        target.connectINET(host_map{m[1]} ?? m[1], m[2].toInt(), 5s);
        # the request is forwarded without the proxy's own header; the server is told to close the connection after its
        # answer, so that each plain request has a connection of its own and is recorded
        string fwd = sprintf("%s %s %s\r\n", m[0], m[3], m[4]);
        bool upgrade = exists req.hdr.upgrade;
        foreach hash<auto> i in (req.hdr.pairIterator()) {
            if (i.key != "proxy-authorization" && i.key != "proxy-connection"
                && (upgrade || i.key != "connection")) {
                fwd += sprintf("%s: %s\r\n", i.key, i.value);
            }
        }
        if (!upgrade) {
            fwd += "connection: close\r\n";
        }
        fwd += "\r\n" + req.rest;
        target.send(fwd);
        relay(s, target);
    }

    #! Relays data in both directions until either side closes
    private relay(Socket a, Socket b) {
        Counter c(1);
        background sub () {
            on_exit c.dec();
            pipe(b, a);
        }();
        pipe(a, b);
        c.waitForZero();
        b.close();
    }

    private pipe(Socket from, Socket to) {
        try {
            while (!quit) {
                if (!from.isDataAvailable(50ms)) {
                    if (!from.isOpen()) {
                        break;
                    }
                    continue;
                }
                *binary b = from.recvBinary(-1, 1s);
                if (!b) {
                    break;
                }
                to.send(b);
            }
        } catch (hash<ExceptionInfo> ex) {
            # a closed connection ends the relay
        }
        try {
            to.shutdown();
        } catch (hash<ExceptionInfo> ex) {
        }
    }
}
