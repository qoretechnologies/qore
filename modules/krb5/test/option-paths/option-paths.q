# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by option-paths.qtest: prints one "caller|files|case|shown|error" line per check.  TEST_DIR is a directory that
# does not exist, and its path holds TEST_NAME

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires ConnectionProvider
%requires RestClient
%requires RestClientIo
%requires UnstructuredRestClient
%requires krb5

const Cases = {
    "cache": {"negotiate_credential_cache": "$TEST_DIR/cc"},
    "cache, FILE:": {"negotiate_credential_cache": "FILE:$TEST_DIR/cc"},
    "cache, DIR:": {"negotiate_credential_cache": "DIR:$TEST_DIR/cc"},
    "cache, DIR::": {"negotiate_credential_cache": "DIR::$TEST_DIR/tkt"},
    "cache, DIR::, relative": {"negotiate_credential_cache": "DIR::no-such/$TEST_NAME/tkt"},
    "cache, DIR::, //": {"negotiate_credential_cache": "DIR::/no-such//$TEST_NAME//tkt"},
    "cache, DIR::, ./": {"negotiate_credential_cache": "DIR::/no-such/./$TEST_NAME/tkt"},
    "cache, DIR::, ../": {"negotiate_credential_cache": "DIR::/no-such/../no-such/$TEST_NAME/tkt"},
    "cache, type in the value": {"negotiate_credential_cache": "$TEST_CACHE"},
    "keytab": {"negotiate_keytab": "$TEST_DIR/kt"},
    "keytab, FILE:": {"negotiate_keytab": "FILE:$TEST_DIR/kt"},
    "key table in memory": {"negotiate_keytab": "MEMORY:$TEST_NAME"},
    "cache in a keyring": {"negotiate_credential_cache": "KEYRING:process:$TEST_NAME"},
    "cache in a keyring, no collection": {"negotiate_credential_cache": "KEYRING:process::$TEST_NAME"},
    # a name that is a part of many words
    "short name in memory": {"negotiate_credential_cache": "MEMORY:$TEST_LETTER"},
};

AbstractConnection sub connection(hash<auto> opts, int port = 1) {
    return new RestConnection({
        "name": "c",
        "display_name": "c",
        "short_desc": "c",
        "desc": "c",
        "url": sprintf("rest://127.0.0.1:%d/", port),
        "opts": opts + {
            "http_version": "1.1",
            "negotiate_auth": True,
            "negotiate_preemptive": True,
            "ping_method": "GET",
            "ping_path": "/",
        },
    });
}

#! returns a connection of the host, which permits the environment variables in its options
AbstractConnection sub lent_connection(hash<auto> opts, int port = 1) {
    AbstractConnection conn = connection(opts, port);
    conn.allowEnvReferences();
    return conn;
}

#! holds the only reference to a connection
class ConnectionHolder {
    public {
        *AbstractConnection conn;
    }

    constructor(AbstractConnection conn) {
        self.conn = conn;
    }
}

#! returns the connection for a client
/** @param opts the options of the connection
    @param how how the client is created
*/
ConnectionHolder sub client_connection(hash<auto> opts, string how) {
    if (how != "platform client") {
        return new ConnectionHolder(lent_connection(opts));
    }
    AbstractConnection conn = new UnstructuredRestConnection({
        "name": "c",
        "display_name": "c",
        "short_desc": "c",
        "desc": "c",
        "url": "unstructuredhttp://127.0.0.1:1/",
        "opts": opts + {
            "apikey": "x",
            "platform_url": "http://127.0.0.1:1",
            "negotiate_auth": True,
            "negotiate_preemptive": True,
        },
    });
    conn.allowEnvReferences();
    return new ConnectionHolder(conn);
}

#! makes a request with a client that a connection creates, when the connection does not exist any more
/** @param holder has the connection
    @param how how the client is created
*/
string sub client_error(ConnectionHolder holder, string how) {
    AbstractRestClient client;
    {
        AbstractConnection conn = remove holder.conn;
        switch (how) {
            case "client": client = conn.get(False); break;
            case "async client": client = conn.getAsync(False); break;
            case "client for another URL": client = conn.get(False).copyWithUrl("http://127.0.0.1:1/x"); break;
            case "async client for another URL":
                client = conn.getAsync(False).copyWithUrl("http://127.0.0.1:1/x");
                break;
            case "platform client": client = cast<UnstructuredRestConnection>(conn).getPlatformClient(); break;
        }
    }
    client.restGet("/");
    return "no error";
}

const ClientForms = ("client", "async client", "client for another URL", "async client for another URL",
    "platform client");

#! runs the poll operation of a ping of a server that accepts connections, and returns its error
/** The operation reads the file when the connection is ready, which can already be so when the operation is created:
    the error of the first of several operations that shows the value is returned

    @param conns the connections, to the port of a socket that listens; the connections wait in its queue
*/
string sub poll_error(list<AbstractConnection> conns) {
    string rv;
    foreach AbstractConnection conn in (conns) {
        date end = now_us() + 30s;
        try {
            AbstractPollOperation op = conn.startPollConnect();
            while (!op.goalReached() && now_us() < end) {
                if (*hash<SocketPollInfo> info = op.continuePoll()) {
                    Socket::poll((info,), 1000);
                }
            }
            return "no error";
        } catch (hash<ExceptionInfo> ex) {
            rv = sprintf("%s: %s", ex.err, ex.desc);
        }
        if (rv.find(ENV.TEST_NAME) != -1) {
            break;
        }
    }
    return rv;
}

#! prints what a ping and the status after it show
sub report(string caller, string files, string name, code c) {
    string text;
    try {
        text = c();
    } catch (hash<ExceptionInfo> ex) {
        *hash<ExceptionInfo> i = ex;
        while (i) {
            text += sprintf("%s: %s %y ", i.err, i.desc, i.arg);
            i = i.next;
        }
    }
    printf("%s|%s|%s|%s|%s\n", caller, files, name, text.find(ENV.TEST_NAME) == -1 ? "hidden" : "shown",
        replace(text, "\n", " "));
}

foreach hash<auto> i in (Cases.pairIterator()) {
    hash<auto> opts = i.value;
    code ping = string sub (AbstractConnection conn) {
        hash<PingInfo> h = conn.ping();
        return h.info + " STATUS: " + conn.status;
    };
    Socket server();
    server.bindINET("127.0.0.1", "0");
    server.listen();
    int port = server.getSocketInfo().port;
    report("host", "-", i.key, string sub () { return ping(connection(opts)); });
    foreach bool allowed in ((False, True)) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(allowed);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
        p.setSandboxManager(sm);
        string files = allowed ? "allowed" : "refused";
        # the host creates the connections, and governed code uses them
        AbstractConnection conn = lent_connection(opts);
        report("governed", files, i.key, string sub () {
            return SandboxManager::callGoverned(string sub () { return ping(conn); }, p);
        });
        report("governed", files, i.key + ", ping that throws", string sub () {
            return SandboxManager::callGoverned(string sub () {
                conn.ping(PF_THROW_EXCEPTION);
                return "no error";
            }, p);
        });
        list<AbstractConnection> conns = map lent_connection(opts, port), xrange(5);
        report("governed", files, i.key + ", poll", string sub () {
            return SandboxManager::callGoverned(string sub () { return poll_error(conns); }, p);
        });
        foreach string form in (ClientForms) {
            ConnectionHolder holder = client_connection(opts, form);
            report("governed", files, i.key + ", " + form, string sub () {
                return SandboxManager::callGoverned(string sub () { return client_error(holder, form); }, p);
            });
        }
    }
}
