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

#! makes a request with a client that a connection creates, when the connection does not exist any more
/** @param opts the options of the connection
    @param how how the client is created
*/
string sub client_error(hash<auto> opts, string how) {
    AbstractRestClient client;
    {
        AbstractConnection conn = how == "platform client"
            ? new UnstructuredRestConnection({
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
            })
            : connection(opts);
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

    @param opts the options of the connection
    @param port the port of a socket that listens; the connections wait in its queue
*/
string sub poll_error(hash<auto> opts, int port) {
    string rv;
    for (int i = 0; i < 5; ++i) {
        AbstractConnection conn = connection(opts, port);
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
    code ping = string sub () {
        AbstractConnection conn = connection(opts);
        hash<PingInfo> h = conn.ping();
        return h.info + " STATUS: " + conn.status;
    };
    code throwing_ping = string sub () {
        connection(opts).ping(PF_THROW_EXCEPTION);
        return "no error";
    };
    Socket server();
    server.bindINET("127.0.0.1", "0");
    server.listen();
    int port = server.getSocketInfo().port;
    code poll = string sub () { return poll_error(opts, port); };
    report("host", "-", i.key, ping);
    foreach bool allowed in ((False, True)) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(allowed);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
        p.setSandboxManager(sm);
        string files = allowed ? "allowed" : "refused";
        report("governed", files, i.key, string sub () { return SandboxManager::callGoverned(ping, p); });
        report("governed", files, i.key + ", ping that throws",
            string sub () { return SandboxManager::callGoverned(throwing_ping, p); });
        report("governed", files, i.key + ", poll",
            string sub () { return SandboxManager::callGoverned(poll, p); });
        foreach string form in (ClientForms) {
            code request = string sub () { return client_error(opts, form); };
            report("governed", files, i.key + ", " + form,
                string sub () { return SandboxManager::callGoverned(request, p); });
        }
    }
}
