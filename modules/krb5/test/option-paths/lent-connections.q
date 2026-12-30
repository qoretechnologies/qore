# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by option-paths.qtest: prints one "code|case|error" line per check.  TEST_DIR is a directory that does not exist.
# Code of a sandbox or of a restricted Program changes the public options of a connection that it was lent, or returns
# a client that it was lent from a connection class of its own

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires ConnectionProvider
%requires RestClient
%requires RestClientIo
%requires krb5
%requires ./FileOperationConnection.qm

const Source = "
%requires RestClient

string sub request(object c, bool async) {
    object client = async ? c.getAsync(False) : c.get(False);
    return client.restGet('/').toString();
}

string sub change_option(object c, string option, string change, bool async) {
    if (change == 'removed') {
        remove c.opts{option};
    } else if (change == 'changed') {
        c.opts{option} = '/other';
    }
    return request(c, async);
}

our object lent;

class OwnConnection inherits RestConnection {
    constructor() : RestConnection({
        'name': 'x',
        'display_name': 'x',
        'short_desc': 'x',
        'desc': 'x',
        'url': 'rest://127.0.0.1:1/',
        'opts': {'negotiate_keytab': '$NOT_SET_77/no-such/host.kt'},
    }) {
    }

    private RestClient getImpl(bool connect = True, *hash<auto> rtopts) {
        return cast<RestClient>(lent);
    }

    private object getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return lent;
    }
}

#! a class whose method calls the one of the base class
class DerivedConnection inherits RestConnection {
    constructor(hash<auto> config) : RestConnection(config) {
    }

    private RestClient getImpl(bool connect = True, *hash<auto> rtopts) {
        return cast<RestClient>(RestConnection::getImpl(connect, rtopts));
    }

    private object getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return RestConnection::getAsyncImpl(connect, rtopts);
    }
}

object sub get_derived(string path) {
    return new DerivedConnection({
        'name': 'x',
        'display_name': 'x',
        'short_desc': 'x',
        'desc': 'x',
        'url': 'rest://127.0.0.1:1/',
        'opts': {
            'negotiate_keytab': path,
            'negotiate_auth': True,
            'negotiate_preemptive': True,
        },
    });
}

string sub return_lent(object client, bool async) {
    lent = client;
    OwnConnection c();
    object o = async ? c.getAsync(False) : c.get(False);
    return o === client ? 'returned' : 'another client';
}

string sub continue_op(object c) {
    c.getOperation().continuePoll();
    return 'done';
}

object sub get_operation(object c) {
    return c.getOperation();
}

object sub get_client(string path, bool async) {
    RestConnection c({
        'name': 'x',
        'display_name': 'x',
        'short_desc': 'x',
        'desc': 'x',
        'url': 'rest://127.0.0.1:1/',
        'opts': {
            'negotiate_keytab': path,
            'negotiate_auth': True,
            'negotiate_preemptive': True,
        },
    });
    return async ? c.getAsync(False) : c.get(False);
}

string sub request_data(binary data, bool async) {
    return request(Serializable::deserialize(data), async);
}

string sub request_own(string path, bool async) {
    return request(new RestConnection({
        'name': 'x',
        'display_name': 'x',
        'short_desc': 'x',
        'desc': 'x',
        'url': 'rest://127.0.0.1:1/',
        'opts': {
            'negotiate_keytab': path,
            'negotiate_auth': True,
            'negotiate_preemptive': True,
        },
    }), async);
}
";

#! for the restricted Program only: a class that a sandbox governs cannot use the private methods of the class
const RestrictedSource = "
class OpConnection inherits RestConnection {
    constructor(string path) : RestConnection({
        'name': 'x',
        'display_name': 'x',
        'short_desc': 'x',
        'desc': 'x',
        'url': 'rest://127.0.0.1:1/',
        'opts': {'negotiate_keytab': path},
    }) {
    }

    object give(object op) {
        return givePathErrors(op);
    }
}

string sub give_and_continue_op(object c) {
    object op = (new OpConnection('$NOT_SET_77/other')).give(c.getOperation());
    op.continuePoll();
    return 'done';
}

string sub give_op(object op) {
    (new OpConnection('$NOT_SET_77/no-such/host.kt')).give(op);
    return 'given';
}
";

#! a connection class of the host that returns the same client again
class CachedConnection inherits RestConnection {
    private {
        RestClient cached;
    }

    constructor(hash<auto> config) : RestConnection(config) {
        cached = cast<RestClient>(RestConnection::getImpl(False));
    }

    private RestClient getImpl(bool connect = True, *hash<auto> rtopts) {
        return cached;
    }
}

hash<auto> sub get_config(string url, hash<auto> opts) {
    return {
        "name": "c",
        "display_name": "c",
        "short_desc": "c",
        "desc": "c",
        "url": url,
        "opts": opts + {"connect_timeout": 2s},
    };
}

hash<auto> sub keytab_config(string path) {
    return get_config("rest://127.0.0.1:1/", {
        "negotiate_keytab": path,
        "negotiate_auth": True,
        "negotiate_preemptive": True,
    });
}

#! returns a connection to lend, with the host's permission for the environment variables in its options
auto sub lend(AbstractConnection conn) {
    conn.allowEnvReferences();
    return conn;
}

Program sub get_program(string kind) {
    Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    if (kind == "sandbox") {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(False);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        p.setSandboxManager(sm);
    }
    p.parse(kind == "sandbox" ? Source : Source + RestrictedSource, "lent");
    return p;
}

string sub get_error(code c) {
    try {
        return "no error: " + c();
    } catch (hash<ExceptionInfo> ex) {
        string rv;
        *hash<ExceptionInfo> i = ex;
        while (i) {
            rv += sprintf("%s: %s %y ", i.err, i.desc, i.arg);
            i = i.next;
        }
        return replace(rv, "\n", " ");
    }
}

foreach string kind in ("sandbox", "restricted") {
    Program p = get_program(kind);
    foreach bool async in (False, True) {
        string form = async ? "async" : "sync";
        foreach string change in ("none", "removed", "changed") {
            printf("%s|%s, key table, option %s|%s\n", kind, form, change, get_error(string sub () {
                return p.callFunction("change_option", lend(new RestConnection(keytab_config("$TEST_DIR/kt"))),
                    "negotiate_keytab", change, async);
            }));
            printf("%s|%s, CA file, option %s|%s\n", kind, form, change, get_error(string sub () {
                return p.callFunction("change_option", lend(new RestConnection(get_config("rests://127.0.0.1:1/",
                    {"ssl_ca_file": "$TEST_DIR/ca.pem", "http_version": "1.1"}))), "ssl_ca_file", change, async);
            }));
        }
        printf("%s|%s, no permission|%s\n", kind, form, get_error(string sub () {
            return p.callFunction("request", new RestConnection(keytab_config("$TEST_DIR/kt")), async);
        }));
        # the host's own client, whose option has no variable
        RestConnection host(keytab_config("/no-such/host.kt"));
        object client = async ? host.getAsync(False) : host.get(False);
        string before = get_error(string sub () { return client.restGet("/").toString(); });
        string result = get_error(string sub () { return p.callFunction("return_lent", client, async); });
        string after = get_error(string sub () { return client.restGet("/").toString(); });
        printf("%s|%s, returned by a class of the code|%s\n", kind, form, result);
        printf("%s|%s, the host's error|%s\n", kind, form, before == after && before ? "the same" : after);
        # a client of other code of this kind, whose option has no variable
        Program other = get_program(kind);
        client = other.callFunction("get_client", "/no-such/host.kt", async);
        before = get_error(string sub () { return client.restGet("/").toString(); });
        get_error(string sub () { return p.callFunction("return_lent", client, async); });
        after = get_error(string sub () { return client.restGet("/").toString(); });
        printf("%s|%s, the error of a client of other code|%s\n", kind, form,
            before == after && before =~ /host\.kt/ ? "the same" : after);
        # connections that the code creates, from data of the host and with an option of its own
        printf("%s|%s, from data|%s\n", kind, form, get_error(string sub () {
            return p.callFunction("request_data", (new RestConnection(keytab_config("$TEST_DIR/kt"))).serialize(),
                async);
        }));
        printf("%s|%s, own connection|%s\n", kind, form, get_error(string sub () {
            return p.callFunction("request_own", "$TEST_DIR/no-such-own", async);
        }));
    }
    # a connection of a class of other code
    if (kind == "restricted") {
        foreach bool async in (False, True) {
            printf("%s|%s, own connection of other code|%s\n", kind, async ? "async" : "sync",
                get_error(string sub () {
                    return p.callFunction("request",
                        get_program(kind).callFunction("get_derived", "$TEST_DIR/no-such-own"), async);
                }));
        }
    }
    # poll operations
    printf("%s|operation|%s\n", kind, get_error(string sub () {
        return p.callFunction("continue_op", lend(new OperationConnection(keytab_config("$TEST_DIR/kt"))));
    }));
    printf("%s|operation created with the connection|%s\n", kind, get_error(string sub () {
        return p.callFunction("continue_op", lend(new EarlyOperationConnection(keytab_config("$TEST_DIR/kt"))));
    }));
    if (kind == "restricted") {
        printf("%s|operation, paths given again|%s\n", kind, get_error(string sub () {
            return p.callFunction("give_and_continue_op", lend(new OperationConnection(keytab_config("$TEST_DIR/kt"))));
        }));
        object op = (new OperationConnection(keytab_config("/no-such/host.kt"))).getOperation();
        string before = get_error(string sub () { op.continuePoll(); return "done"; });
        string result = get_error(string sub () { return p.callFunction("give_op", op); });
        string after = get_error(string sub () { op.continuePoll(); return "done"; });
        printf("%s|operation of the host|%s\n", kind, result);
        printf("%s|operation, the host's error|%s\n", kind, before == after && before ? "the same" : after);
        op = get_program(kind).callFunction("get_operation",
            new OperationConnection(keytab_config("/no-such/host.kt")));
        before = get_error(string sub () { op.continuePoll(); return "done"; });
        get_error(string sub () { return p.callFunction("give_op", op); });
        after = get_error(string sub () { op.continuePoll(); return "done"; });
        printf("%s|operation, the error of one of other code|%s\n", kind,
            before == after && before ? "the same" : after);
    }
    # the client of a class that returns it again was given to a class of other code first
    CachedConnection cached(keytab_config("$TEST_DIR/kt"));
    cached.allowEnvReferences();
    get_error(string sub () { return p.callFunction("return_lent", cached.get(False), False); });
    printf("%s|other code|%s\n", kind, get_error(string sub () {
        return get_program(kind).callFunction("request", cached, False);
    }));
}
