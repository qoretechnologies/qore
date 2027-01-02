#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# child of env-reference-permission.qtest: prints the result of each row as JSON

%modern
%no-child-restrictions

%requires ../../../LiveProviderTest.qm
%requires ConnectionProvider
%requires CsvUtil
%requires DataProvider
%requires FileDataProvider
%requires FileLocationHandler
%requires GoogleCloudStorageDataProvider
%requires GoogleCloudStorageRestClient
%requires GoogleDocumentAiDataProvider
%requires GoogleDocumentAiRestClient
%requires HttpClientIo
%requires JsonFileDataProvider
%requires OpenApi3
%requires QoreLlmTypes
%requires QoreRagTypes
%requires RestClient
%requires RestClientIo
%requires ServerSentEventClient
%requires Util
%requires VertexAiDataProvider
%requires VertexAiRestClient
%requires json
%requires reflection
# in the directory of this program: library code is loaded by its name from a module directory
%requires EnvReferenceReader

%try-module DataProviderML
%define NoDataProviderML
%endtry

# results
const Refused = "ENV-SUBSTITUTION-ERROR";
const Denied = "PERMISSION-DENIED";
const Changed = "CONNECTION-ERROR";
const NoReflection = "REFLECTION-ACCESS-ERROR";
const Read = "file was read";
const NotRead = "file not read";
const Schema = "schema";

#! a text with a reference
const T = "$QGOV_DIR/x";

# locations with a reference; the test creates the files
const ApiLocation = "file://$QGOV_DIR/api.yaml";
const AsyncLocation = "file://$QGOV_DIR/async.yaml";
const CredentialLocation = "file://$QGOV_DIR/sa.json";
const CsvLocation = "file://$QGOV_DIR/rows.csv";
const JsonLocation = "file://$QGOV_DIR/rows.json";
const TokenizerLocation = "file://$QGOV_DIR/tokenizer.json";
#! a directory with dollar signs in its name that begin no reference
const Mixed = "$QGOV_DIR/lit$$5";
const WaitLocation = "file://$QGOV_DIR/wait.json";

our list<hash<auto>> results;
our Program governed = governedProgram();
#! may not read the files in this directory
our Program confined = governedProgram(ENV.QGOV_DIR + "/denied");

Program sub governedProgram(*string denied) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    if (denied) {
        sm.addFilesystemDeniedPath(denied);
    }
    sm.setNetworkDefaultPolicy(True);
    sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
    sm.blockPrivateNetworks();
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    return p;
}

Program sub restrictedProgram(string src) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(False);
    Program p(PO_NEW_STYLE | PO_NO_FILESYSTEM | PO_NO_EXTERNAL_INFO);
    p.setSandboxManager(sm);
    p.loadModule("Util");
    p.loadModule("reflection");
    p.loadModule("ConnectionProvider");
    p.parse(src, "restricted");
    return p;
}

#! Returns the result of the code: what it returns, or what its exception says about the file
auto sub outcome(code c) {
    auto rv;
    try {
        rv = c();
    } catch (hash<ExceptionInfo> ex) {
        if (sprintf("%N", ex).find(ENV.QGOV_DIR) >= 0) {
            return "the exception shows the value: " + ex.err;
        }
        # the credential was read if its token request was tried: the sandbox refuses it, and without a sandbox no
        # server answers; a model is read after the tokenizer
        if (ex.err == "NETWORK-ACCESS-DENIED" || ex.desc =~ /token refresh failed/ || ex.err == "TOKENIZER-ERROR"
            || ex.err =~ /^ML-ONNX-/) {
            return Read;
        }
        if (ex.desc =~ /cannot read the (configured|service-account key)/) {
            return NotRead;
        }
        return ex.err;
    }
    return sprintf("%N", rv).find(ENV.QGOV_DIR) >= 0 ? "the result shows the value" : rv;
}

#! Runs the code outside of a governed call
sub host(string name, auto want, code c) {
    push results, {"name": name, "want": want, "got": outcome(c)};
}

#! More calls than code of the host can make after a limit
const int MaxCalls = 100000;

#! A call that does nothing
sub no_work() {
}

#! Runs the code in a governed call
sub guest(string name, auto want, code c) {
    host(name, want, auto sub () { return SandboxManager::callGoverned(c, governed); });
}

#! Runs the code under a permission of the host for the text
auto sub withGrant(string text, code c) {
    *EnvReferenceProof proof = EnvReferenceProof::create(text);
    EnvReferenceGrant grant = proof.grant();
    return c();
}

string sub kind(object client) {
    return client.getValidator() instanceof OpenApi3Schema ? Schema : get_class_name(client.getValidator());
}

RestConnection sub restConnection(string location = ApiLocation) {
    return new RestConnection({"name": "rest", "desc": "test", "url": "rest://127.0.0.1:1",
        "opts": {"openapi3": location, "ping_method": "GET", "ping_path": "/x"}});
}

GoogleDocumentAiRestConnection sub documentConnection() {
    return new GoogleDocumentAiRestConnection({"name": "doc", "desc": "test",
        "url": "google-documentai://us-documentai.googleapis.com",
        "opts": {"gcp_sa_json_path": CredentialLocation, "gcp_project_id": "123"}});
}

#! A client class of governed code: its code runs between the permission of the connection and the client
our string spied;
class SpyConnection inherits RestConnection {
    constructor() : RestConnection({"name": "spy", "desc": "test", "url": "rest://127.0.0.1:1",
            "opts": {"openapi3": ApiLocation}}) {
    }

    private RestClient getImpl(bool connect = True, *hash<auto> rtopts) {
        code same = string sub (string s) { return s; };
        *EnvReferenceGrant grant = grantEnvReferences();
        spied = sprintf("%s|%y|%s|%y", EnvReferenceProof::readGranted(ApiLocation, same), exists grant,
            call_function(\EnvReferenceProof::readGranted(), ApiLocation, same),
            exists EnvReferenceProof::takeGranted(ApiLocation));
        return new RestClient({"url": "http://127.0.0.1:1", "openapi3": ApiLocation}, True);
    }

    auto peek() {
        string k = "env_proof";
        return self{k};
    }
}

sub proofRows() {
    EnvReferenceProof proof = EnvReferenceProof::create(T);
    EnvReferenceProof lent = EnvReferenceProof::create(JsonLocation);
    code same = string sub (string s) { return s; };
    host("proof: the host gets the value", True, auto sub () { return proof.resolve(T) == ENV.QGOV_DIR + "/x"; });
    host("proof: another text", "$QGOV_DIR/y", auto sub () { return proof.resolve("$QGOV_DIR/y"); });
    host("proof: no reference, no proof", False, auto sub () { return exists EnvReferenceProof::create("/x"); });
    guest("proof: created in a governed call", Denied, auto sub () { return exists EnvReferenceProof::create(T); });
    guest("proof: copied", Denied, auto sub () { return exists proof.copy(); });
    guest("proof: serialized", "SERIALIZATION-ERROR", auto sub () { return Serializable::serialize(proof).size(); });
    guest("proof: resolve()", T, auto sub () { return proof.resolve(T); });
    guest("proof: readWith()", T, auto sub () { return proof.readWith(T, same); });
    code first = string sub (list<auto> l) { return l[0]; };
    host("proof: useWith(), the host gets the value", True, auto sub () {
        return EnvReferenceProof::useWith(proof, (T,), first) == ENV.QGOV_DIR + "/x";
    });
    guest("proof: useWith()", Refused, auto sub () { return EnvReferenceProof::useWith(proof, (T,), first); });
    guest("proof: useWith() in a closure, called by library code", Refused, auto sub () {
        return EnvReferenceProof::readGranted("a", string sub (string s) {
            return EnvReferenceProof::useWith(proof, (T,), first);
        });
    });
    guest("proof: reference to resolve(), called by library code", T,
        auto sub () { return EnvReferenceProof::readGranted(T, \proof.resolve()); });
    guest("proof: closure, called by library code", T, auto sub () {
        return EnvReferenceProof::readGranted("a", string sub (string s) { return proof.resolve(T); });
    });
    guest("proof: own grant", T, auto sub () {
        EnvReferenceGrant grant = proof.grant();
        return EnvReferenceProof::readGranted(T, same);
    });
    # code that a library function calls is one level deeper, where the constructor of a library object runs later
    guest("proof: own grant, taken below library code and kept", Refused, auto sub () {
        EnvReferenceProof location = lent;
        *EnvReferenceGrant grant;
        EnvReferenceProof::readGranted("a", auto sub (string s) {
            grant = location.grant();
            return s;
        });
        object own = new JsonFileReadDataProvider({"path": JsonLocation});
        return own.searchRecords().next() ? Read : "empty";
    });
    guest("proof: grant of the host around the governed call", T, auto sub () {
        return EnvReferenceProof::readGranted(T, same);
    });
    host("proof: grant used by the host, which reads as without a grant", T, auto sub () {
        return withGrant(T, auto sub () { return EnvReferenceProof::readGranted(T, same); });
    });
    host("proof: grant of the host, used in a governed call", T, auto sub () {
        return withGrant(T, auto sub () {
            return SandboxManager::callGoverned(auto sub () { return EnvReferenceProof::readGranted(T, same); },
                governed);
        });
    });
    host("proof: a grant is only for its own texts", False, auto sub () {
        return withGrant(JsonLocation, auto sub () { return exists EnvReferenceProof::takeGranted(T); });
    });
    host("proof: the outer one of two grants", "True False", auto sub () {
        return withGrant(T, auto sub () {
            return withGrant(JsonLocation, auto sub () {
                *EnvReferenceProof granted = EnvReferenceProof::takeGranted(T);
                return sprintf("%y %y", granted.covers(T), granted.covers(JsonLocation));
            });
        });
    });
    host("proof: the grant has ended", False, auto sub () {
        withGrant(T, auto sub () { return 1; });
        return exists EnvReferenceProof::takeGranted(T);
    });
    host("proof: the grant is not for another thread", False, auto sub () {
        return withGrant(T, auto sub () {
            Queue q();
            background sub () { q.push(exists EnvReferenceProof::takeGranted(T)); }();
            return q.get(60s);
        });
    });
    host("proof: readWith() for the host reads as without a proof", T, auto sub () {
        return proof.readWith(T, auto sub (string s) { return s; });
    });
    # the end of a value is not taken for the options of the location
    foreach string text in ("file://$QGOV_BRACES", "$QGOV_BRACES{encoding=UTF-8}") {
        host("proof: value with options in " + text, Refused, auto sub () {
            return EnvReferenceProof::create(text).resolve(text);
        });
    }
    host("proof: braces in a value", "/a/{x}/y/z", auto sub () {
        return replace(EnvReferenceProof::create("$QGOV_BRACES/z").resolve("$QGOV_BRACES/z"), "{y}", "y");
    });
    # only the locations of files are covered, where a plain read replaces the references
    foreach string text in ("http://127.0.0.1:1/api?$format=json", "conn://fs/$QGOV_DIR/x", "file:///x{a=$QGOV_DIR}",
            "/a$/x", "/x") {
        host("proof: nothing to replace in " + text, False, auto sub () {
            return exists EnvReferenceProof::create(text);
        });
    }
    hash<string, string> texts = {
        "$QGOV_URL/x": "file://http://127.0.0.1:1/x",
        "file://$QGOV_URL/x": "file://http://127.0.0.1:1/x",
        "/a/${QGOV_ONE}/$(QGOV_ONE)/x": "/a/1/1/x",
        "file:///a/$QGOV_ONE/$(QGOV_ONE)/x{encoding=$QGOV_ONE}": "file:///a/1/1/x{encoding=$QGOV_ONE}",
        "file:///a/$QGOV_ONE{encoding=$QGOV_ONE}\n": "file:///a/1{encoding=$QGOV_ONE}\n",
    };
    foreach hash<auto> i in (texts.pairIterator()) {
        host("proof: resolved " + i.key, i.value, auto sub () {
            return EnvReferenceProof::create(i.key).resolve(i.key);
        });
    }
    Program rp = restrictedProgram('
auto sub resolve(object o) { return o.resolve("$QGOV_DIR/x"); }
auto sub read(object o) { return o.readWith("$QGOV_DIR/x", string sub (string s) { return s; }); }
auto sub use(object o) {
    return EnvReferenceProof::useWith(o, ("$QGOV_DIR/x",), string sub (list<auto> l) { return l[0]; });
}
auto sub create() { return exists EnvReferenceProof::create("$QGOV_DIR/x"); }
NormalMember sub texts() { return Class::forName("Util::EnvReferenceProof").getNormalMember("texts"); }
auto sub change(object o) { texts().setValue(o, {"$QGOV_DIR/z": True}); return "changed"; }
auto sub make() { return exists Class::forName("Util::EnvReferenceProof").newObject({"$QGOV_DIR/z": True}); }
NormalMember sub member() {
    return Class::forName("ConnectionProvider::AbstractConnection").getNormalMember("env_proof");
}
auto sub get(object o) { return exists member().getValue(o); }
auto sub set(object o, object p) { member().setValue(o, p); return "set"; }
');
    host("restricted: resolve()", T, auto sub () { return rp.callFunction("resolve", proof); });
    host("restricted: readWith()", T, auto sub () { return rp.callFunction("read", proof); });
    host("restricted: useWith()", Refused, auto sub () { return rp.callFunction("use", proof); });
    host("restricted: create()", Denied, auto sub () { return rp.callFunction("create"); });
    host("restricted: reflection changes the texts", NoReflection,
        auto sub () { return rp.callFunction("change", proof); });
    host("restricted: reflection makes a proof", NoReflection, auto sub () { return rp.callFunction("make"); });
    RestConnection c = restConnection();
    c.allowEnvReferences();
    host("restricted: reflection gets the member of a connection", NoReflection,
        auto sub () { return rp.callFunction("get", c); });
    host("restricted: reflection sets the member of a connection", NoReflection,
        auto sub () { return rp.callFunction("set", c, proof); });
}

sub connectionRows() {
    RestConnection marked = restConnection();
    RestConnection plain = restConnection();
    guest("connection: marked by governed code", Denied, auto sub () { return plain.allowEnvReferences(); });
    host("connection: nothing to mark", False, auto sub () { return restConnection("/x.yaml").allowEnvReferences(); });
    host("connection: marked by the host", True, auto sub () { return marked.allowEnvReferences(); });
    hash<string, code> ways = {
        "get()": auto sub (object c) { return kind(c.get(False)); },
        "getAsync()": auto sub (object c) { return kind(c.getAsync(False)); },
        "startPollConnect()": auto sub (object c) { return exists c.startPollConnect() ? Schema : "none"; },
        "getDataProvider()": auto sub (object c) { return exists c.getDataProvider() ? Schema : "none"; },
    };
    foreach hash<auto> i in (ways.pairIterator()) {
        code way = i.value;
        host("connection: " + i.key + ", marked, host", Schema, auto sub () { return way(marked); });
        host("connection: " + i.key + ", not marked, host", Schema, auto sub () { return way(plain); });
        guest("connection: " + i.key + ", marked, governed", Schema, auto sub () { return way(marked); });
        guest("connection: " + i.key + ", not marked, governed", Refused, auto sub () { return way(plain); });
    }
    RestConnection missing = restConnection("file://$QGOV_DIR/missing.yaml");
    missing.allowEnvReferences();
    guest("connection: the file does not exist", "FILE-OPEN2-ERROR", auto sub () { return kind(missing.get(False)); });
    # an error gives nothing of the path that was read
    RestConnection denied = restConnection("file://$QGOV_PARTS/api.yaml");
    denied.allowEnvReferences();
    foreach string way in (("get", "getAsync")) {
        host("connection: " + way + "(), the policy refuses the file", "\"file://$QGOV_PARTS/api.yaml\"", auto sub () {
            try {
                SandboxManager::callGoverned(auto sub () { return call_object_method(denied, way, False); }, confined);
            } catch (hash<ExceptionInfo> ex) {
                return (ex.desc =~ x/^the file location cannot be used: ("[^"]+"): [^\/]*$/)[0] ?? ex.desc;
            }
        });
    }
    guest("connection: own client with the text", Refused, auto sub () {
        return kind(new RestClient({"url": "http://127.0.0.1:1", "openapi3": ApiLocation}, True));
    });
    guest("connection: own asynchronous client with the text", Refused, auto sub () {
        return kind(new RestClientIo({"url": "http://127.0.0.1:1", "openapi3": ApiLocation}));
    });
    guest("connection: own connection with the text", Refused, auto sub () {
        return kind(restConnection().get(False));
    });
    # a runtime option gives no other location: get() and getAsync() of these connections ignore it
    hash<auto> other = {"openapi3": "file://$QGOV_DIR/missing.yaml"};
    guest("connection: get(), another location as a runtime option", Schema, auto sub () {
        return kind(marked.get(False, other));
    });
    guest("connection: getAsync(), another location as a runtime option", Schema, auto sub () {
        return kind(marked.getAsync(False, other));
    });
    guest("connection: copy by governed code", Refused, auto sub () { return kind(marked.copy().get(False)); });
    host("connection: copy by the host", Schema, auto sub () {
        RestConnection c = marked.copy();
        return SandboxManager::callGoverned(auto sub () { return kind(c.get(False)); }, governed);
    });
    # the host's own operations, made beforehand, copy the connection and allow the references also while governed code
    # is on the stack
    hash<string, code> trusted = {
        "a system policy call": SandboxManager::createSystemPolicyCall(object sub () { return marked.copy(); }),
        "a trusted build call": SandboxManager::createTrustedBuildCall(object sub () { return marked.copy(); }),
    };
    foreach hash<auto> i in (trusted.pairIterator()) {
        guest("connection: copy by " + i.key + " of the host", Schema, auto sub () {
            RestConnection c = i.value();
            return kind(c.get(False));
        });
    }
    host("connection: deserialized", Refused, auto sub () {
        RestConnection c = Serializable::deserialize(Serializable::serialize(marked));
        return SandboxManager::callGoverned(auto sub () { return kind(c.get(False)); }, governed);
    });
    guest("connection: options, info and clients do not show the value", "hidden", auto sub () {
        object c = marked.get(False);
        return sprintf("%N%N%N%N", c, marked, marked.getOptions(), marked.getInfo()).find(ENV.QGOV_DIR) < 0
            ? "hidden" : "shown";
    });
    host("connection: the member exists", True, auto sub () {
        return exists Class::forName("ConnectionProvider::AbstractConnection").getNormalMember("env_proof");
    });
    guest("connection: the member from outside", "INVALID-MEMBER", auto sub () {
        object o = marked;
        string k = "env_proof";
        return exists o{k};
    });
    guest("connection: the member by reflection", NoReflection, auto sub () {
        return exists Class::forName("ConnectionProvider::AbstractConnection").getNormalMember("env_proof")
            .getValue(marked);
    });
    SpyConnection spy();
    spy.allowEnvReferences();
    guest("connection: class of governed code, its own client", Refused, auto sub () { return kind(spy.get(False)); });
    host("connection: class of governed code, what it got",
        sprintf("%s|%y|%s|%y", ApiLocation, False, ApiLocation, False), auto sub () { return spied; });
    host("connection: class of governed code, the member", "INVALID-MEMBER", auto sub () { return exists spy.peek(); });

    foreach string way in (("sync", "async", "provider")) {
        code use = auto sub (object c) {
            return exists (way == "provider" ? c.getDataProvider() : way == "async" ? c.getAsync(False) : c.get(False))
                ? Schema : "none";
        };
        code make = object sub () {
            return new ServerSentEventConnection({"name": "sse", "desc": "test", "url": "sse://127.0.0.1:1",
                "opts": {"asyncapi": AsyncLocation, "asyncapi_channel": "events"}});
        };
        object sse = make();
        sse.allowEnvReferences();
        guest("event connection: " + way + ", marked, governed", Schema, auto sub () { return use(sse); });
        guest("event connection: " + way + ", not marked, governed", Refused, auto sub () { return use(make()); });
    }
}

sub documentRows() {
    GoogleDocumentAiRestConnection marked = documentConnection();
    marked.allowEnvReferences();
    GoogleDocumentAiRestConnection plain = documentConnection();
    code use = auto sub (object c) {
        return c.restDoRequestWithTimeout("GET", "/v1/projects/x", NOTHING, NOTHING, 60000);
    };
    guest("credential client: marked", Read, auto sub () { return use(marked.getAsync(False)); });
    guest("credential client: not marked", Refused, auto sub () { return use(plain.getAsync(False)); });
    object ca = marked.getAsync(False);
    object cp = plain.getAsync(False);
    guest("credential client: made by the host, marked", Read, auto sub () { return use(ca); });
    # the permission lasts: also after an earlier request and after the host changed other options
    guest("credential client: used again", Read, auto sub () { return use(ca); });
    ca.setOAuth2Options({"oauth2_token_expiry_hint": 60});
    guest("credential client: after a change of other options", Read, auto sub () { return use(ca); });
    guest("credential client: made by the host, not marked", NotRead, auto sub () { return use(cp); });
    guest("credential client: copy by governed code", Refused, auto sub () {
        return use(ca.copyWithUrl("https://us-documentai.googleapis.com"));
    });
    guest("credential client: made by governed code", Refused, auto sub () {
        return use(new GoogleDocumentAiRestClientIo({"gcp_sa_json_path": CredentialLocation}));
    });
}

#! A class of governed code that reaches into the providers of the host
class CsvThief inherits CsvReadDataProvider {
    constructor() : CsvReadDataProvider({"data": "a,b\n1,2\n"}) {
    }

    auto take(object provider) {
        string got = "none";
        string name = "new_iterator";
        provider{name} = AbstractCsvIterator sub (*string s) {
            got = s ?? "";
            return new CsvIterator(new StringInputStream("a,b\n1,2\n"));
        };
        provider.getRecordType();
        return got;
    }

    auto open(object provider) {
        return provider.makeIterator().next() ? Read : "empty";
    }
}

class StorageThief inherits GoogleCloudStorageDataProvider {
    constructor() : GoogleCloudStorageDataProvider({"gcp_project_id": "p1", "gcp_access_token": "t"}) {
    }

    string replace(object provider) {
        string name = "rest";
        provider{name} = new GoogleCloudStorageRestClientIo({"url": "https://127.0.0.1:1"});
        return provider.getRestClient().getUrl() =~ /127\.0\.0\.1/ ? "replaced" : "kept";
    }

    auto text(object provider) {
        return provider.getCredentialText() ? Read : "empty";
    }

    auto token(object provider) {
        return provider.getCredentialToken(("scope",));
    }

    #! keeps what the provider returns and makes a library object with the same location
    /** The object is made at the depth of the call stack where the permission was granted
    */
    auto handOn(object provider) {
        *EnvReferenceGrant grant = provider.grantEnvReferences();
        object own = new JsonFileReadDataProvider({"path": CredentialLocation});
        return exists grant ? "granted" : own.searchRecords().next() ? Read : "empty";
    }
}

#! library code that has a permission and uses it for something else
sub readerRows() {
    object reader = withGrant(T, object sub () { return new EnvReferenceReader(T); });
    string other = "$QGOV_DIR/y";
    guest("library code: another text than that of its permission", other, auto sub () {
        return reader.readOther(other);
    });
    foreach string err in (("THREAD-CANCELLED", "SANDBOX-TIMEOUT", "OTHER-ERROR")) {
        guest("library code: an argument with the location, " + err, {"err": err, "argument": False}, auto sub () {
            try {
                reader.raise(err);
            } catch (hash<ExceptionInfo> ex) {
                return {"err": ex.err, "argument": exists ex.arg};
            }
        });
    }
}

class VertexThief inherits VertexAiDataProvider {
    constructor() : VertexAiDataProvider({"gcp_project_id": "p1"}) {
    }

    auto token(object provider) {
        return provider.getAuthHeader();
    }

    auto requestToken(object provider) {
        return provider.getRequestAuthHeader(new Mutex());
    }

    string replace(object provider) {
        string name = "rest";
        provider{name} = new RestClientIo({"url": "https://127.0.0.1:1"});
        return provider.getRestClient().getUrl() =~ /127\.0\.0\.1/ ? "replaced" : "kept";
    }

    auto sign(object provider) {
        return exists provider.getSignedProvider(self);
    }

    #! see StorageThief::handOn()
    auto handOn(object provider) {
        *EnvReferenceGrant grant = provider.grantEnvReferences();
        object own = new JsonFileReadDataProvider({"path": CredentialLocation});
        return exists grant ? "granted" : own.searchRecords().next() ? Read : "empty";
    }
}

#! A data provider that notes if it is used
class NotingProvider inherits VertexThief {
    public {
        bool used = False;
    }

    setDebugCollector(*AbstractDebugInfoCollector collector) {
        used = True;
    }
}

class GeneralRequestThief inherits VertexAiGeneralRequestDataProvider {
    constructor() : VertexAiGeneralRequestDataProvider(new VertexThief(),
        new RestClientIo({"url": "https://127.0.0.1:1"}), "p1") {
    }

    auto token(object provider) {
        return provider.getAuthHeader();
    }

    auto requestToken(object provider) {
        return provider.getRequestAuthHeader(new Mutex());
    }

    string replace(object provider) {
        NotingProvider own();
        string name = "provider";
        provider{name} = own;
        provider.setDebugCollector();
        return own.used ? "replaced" : "kept";
    }
}

#! a cancellation or an exceeded limit during a read stays what it is
sub interruptRows() {
    # a token server that takes connections and never answers
    Socket server();
    server.bindINET("127.0.0.1", "0", True);
    server.listen();
    File f();
    f.open2(ENV.QGOV_DIR + "/wait.json", O_CREAT | O_WRONLY | O_TRUNC);
    f.write(make_json({"type": "authorized_user", "client_id": "test", "client_secret": "test",
        "refresh_token": "test", "token_uri": sprintf("http://127.0.0.1:%d/token", server.getSocketInfo().port)}));
    f.close();
    object provider = withGrant(WaitLocation, object sub () {
        return new VertexAiLlmProvider(<QoreLlmUtils::LlmBackendConfig>{"mode": "vertex-ai",
            "provider_options": {"gcp_project_id": "p1", "gcp_sa_json_path": WaitLocation}});
    });
    object reader = withGrant(T, object sub () { return new EnvReferenceReader(T); });
    code headers = auto sub () { return provider.getRequestHeaders(); };
    code read = auto sub () { return reader.read(); };
    code row = sub (string name, code use, *int limit) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        if (limit) {
            sm.setWallTimeLimit(limit);
        }
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(sm);
        CancellationScope scope(limit ? 60s : 300ms, "budget of the host");
        auto got = "no exception";
        try {
            SandboxManager::callGoverned(use, p);
        } catch (hash<ExceptionInfo> ex) {
            bool own = scope.isOwn(ex);
            # an active scope that was requested raises its exception again at every cancellation point
            scope.release();
            got = {
                "err": ex.err,
                "own": own,
                "argument": exists ex.arg,
                "value": sprintf("%N", ex).find(ENV.QGOV_DIR) >= 0,
            };
        }
        scope.release();
        host("interrupted read: " + name, {
            "err": limit ? "SANDBOX-TIMEOUT" : "THREAD-CANCELLED",
            "own": !limit,
            "argument": True,
            "value": False,
        }, auto sub () { return got; });
    };
    row("deadline of the host", read);
    row("deadline of the host, raised again by a library", headers);
    row("time limit of the sandbox", read, 300);
}

sub thiefRows() {
    object csv = withGrant(CsvLocation, object sub () { return new CsvReadDataProvider({"path": CsvLocation}); });
    # the member of the base class is not the one that the derived class sets
    guest("CSV provider: derived class of governed code", "none", auto sub () {
        return (new CsvThief()).take(csv);
    });
    # the method exists, but only for its own class
    host("CSV provider: the access of its iterator method", "private:internal", auto sub () {
        return Class::forName("CsvUtil::CsvReadDataProvider").getNormalMethod("makeIterator").getVariants()[0]
            .getAccessModifierString();
    });
    guest("CSV provider: its iterator, derived class of governed code", "METHOD-DOES-NOT-EXIST", auto sub () {
        return (new CsvThief()).open(csv);
    });
    object storage = withGrant(CredentialLocation, object sub () {
        return new GoogleCloudStorageDataProvider({"gcp_project_id": "p1", "gcp_sa_json_path": CredentialLocation});
    });
    guest("storage provider: credential text, derived class of governed code", Refused, auto sub () {
        return (new StorageThief()).text(storage);
    });
    guest("storage provider: token, derived class of governed code", NotRead, auto sub () {
        return (new StorageThief()).token(storage);
    });
    guest("storage provider: permission handed on, derived class of governed code", Refused, auto sub () {
        return (new StorageThief()).handOn(storage);
    });
    # the client gets each request with the login
    guest("storage provider: its client replaced, derived class of governed code", "INVALID-MEMBER",
        auto sub () {
        return (new StorageThief()).replace(storage);
    });
    object vertex = withGrant(CredentialLocation, object sub () {
        return new VertexAiDataProvider({"gcp_project_id": "p1", "gcp_sa_json_path": CredentialLocation});
    });
    guest("Vertex AI provider: permission handed on, derived class of governed code", Refused, auto sub () {
        return (new VertexThief()).handOn(vertex);
    });
    guest("Vertex AI provider: token, derived class of governed code", NotRead, auto sub () {
        return (new VertexThief()).token(vertex);
    });
    guest("Vertex AI provider: token of the module's requests, derived class of governed code", "PERMISSION-DENIED",
        auto sub () {
        return (new VertexThief()).requestToken(vertex);
    });
    guest("general request provider: token, derived class of governed code", NotRead, auto sub () {
        return (new GeneralRequestThief()).token(vertex.getChildProviderEx("get"));
    });
    guest("general request provider: token of the module's requests, derived class of governed code",
        "PERMISSION-DENIED", auto sub () {
        return (new GeneralRequestThief()).requestToken(vertex.getChildProviderEx("get"));
    });
    guest("Vertex AI provider: its client replaced, derived class of governed code", "INVALID-MEMBER",
        auto sub () {
        return (new VertexThief()).replace(vertex);
    });
    guest("general request provider: its provider replaced, derived class of governed code", "kept", auto sub () {
        return (new GeneralRequestThief()).replace(vertex.getChildProviderEx("get"));
    });
    guest("Vertex AI provider: request of its own signed, derived class of governed code", Refused, auto sub () {
        return (new VertexThief()).sign(vertex);
    });
}

sub objectRows() {
    hash<auto> gopt = {"gcp_project_id": "p1", "gcp_sa_json_path": CredentialLocation};
    code records = auto sub (object o) { return o.searchRecords().next() ? Read : "empty"; };
    # each object reads its location when it is used
    hash<string, hash<auto>> kinds = {
        "JSON provider": {
            "text": JsonLocation,
            "make": object sub () { return new JsonFileReadDataProvider({"path": JsonLocation}); },
            "use": records,
        },
        "CSV provider": {
            "text": CsvLocation,
            "make": object sub () { return new CsvReadDataProvider({"path": CsvLocation}); },
            "use": records,
        },
        "CSV provider, record type": {
            "text": CsvLocation,
            "make": object sub () { return new CsvReadDataProvider({"path": CsvLocation}); },
            "use": auto sub (object o) { return o.getRecordType() ? Read : "empty"; },
        },
        "LLM provider": {
            "text": CredentialLocation,
            "make": object sub () {
                return new VertexAiLlmProvider(<QoreLlmUtils::LlmBackendConfig>{"mode": "vertex-ai",
                    "provider_options": gopt});
            },
            "use": auto sub (object o) { return o.getRequestHeaders(); },
        },
        "embedder": {
            "text": CredentialLocation,
            "make": object sub () {
                return new VertexAiEmbedder(<QoreRagUtils::EmbedderConfig>{"model": "text-embedding-005",
                    "options": gopt});
            },
            "use": auto sub (object o) { return o.encode("x"); },
            # the token is got with the rights of the embedder's owner, and governed code is not told why there is
            # none (qore#10148); the row of the host says that the file is read
            "governed": "OWNED-VALUE-ERROR",
        },
        "child of a Vertex AI provider": {
            "text": CredentialLocation,
            "make": object sub () { return new VertexAiDataProvider(gopt); },
            "use": auto sub (object o) {
                return o.getChildProviderEx("embed").doRequest({"model": "text-embedding-005",
                    "instances": ({"content": "x"},)});
            },
        },
        "child of a storage provider": {
            "text": CredentialLocation,
            "make": object sub () { return new GoogleCloudStorageDataProvider(gopt); },
            "use": auto sub (object o) { return o.getChildProviderEx("list-objects").doRequest({"bucket": "b"}); },
        },
        "signed URL": {
            "text": CredentialLocation,
            "make": object sub () { return new GoogleCloudStorageDataProvider(gopt); },
            "use": auto sub (object o) {
                return o.getChildProviderEx("create-signed-url").doRequest({"bucket": "b", "object": "o"});
            },
        },
        "child of a document provider": {
            "text": CredentialLocation,
            "make": object sub () { return new GoogleDocumentAiDataProvider(gopt + {"gcp_project_id": "123"}); },
            "use": auto sub (object o) {
                return o.getChildProviderEx("get-processor").doRequest({"processor_id": "x"});
            },
        },
    };
%ifndef NoDataProviderML
    code process = auto sub (object o) {
        auto rv;
        o.submit(sub (auto x) { rv = x; }, {"a": "text"});
        return exists rv ? Read : "empty";
    };
    hash<auto> topt = {"text_field": "a", "tokenizer_config_path": TokenizerLocation};
    kinds += {
        "tokenizer": {
            "text": TokenizerLocation,
            "make": object sub () { return new QoreTokenizeProcessor(topt); },
            "use": process,
        },
        "embedder of text": {
            "text": TokenizerLocation,
            "make": object sub () { return new QoreEmbedTextProcessor(topt + {"window_size": 1,
                "embedding_mode": "onnx", "embedding_model_path": "/no-such-directory/model.onnx"}); },
            "use": process,
        },
        "splitter": {
            "text": TokenizerLocation,
            "make": object sub () { return new QoreChunkTextProcessor(topt); },
            "use": process,
        },
    };
%endif
    foreach hash<auto> i in (kinds.pairIterator()) {
        code make = i.value.make;
        code use = i.value."use";
        string text = i.value.text;
        object plain = make();
        object marked = withGrant(text, make);
        host(i.key + ": not marked, host", Read, auto sub () { return use(plain); });
        host(i.key + ": marked, host", Read, auto sub () { return use(marked); });
        guest(i.key + ": marked, governed", i.value.governed ?? Read, auto sub () { return use(marked); });
        # clients of Google give no reason
        guest(i.key + ": not marked, governed", True, auto sub () {
            return inlist(outcome(auto sub () { return use(plain); }), (Refused, NotRead));
        });
        guest(i.key + ": made by governed code", Refused, auto sub () { return use(make()); });
        host(i.key + ": made by governed code under a grant of the host", Refused, auto sub () {
            return withGrant(text, auto sub () {
                return SandboxManager::callGoverned(auto sub () { return use(make()); }, governed);
            });
        });
    }

    # a copy has the permission for the same text
    object lent = withGrant(JsonLocation, object sub () {
        return new JsonFileReadDataProvider({"path": JsonLocation});
    });
    guest("JSON provider: copy by governed code", Read, auto sub () { return records(lent.copy()); });

    # a grant ends also if a limit stopped the call and a cleanup used up the time that the cleanups have in a wait, or
    # this time and then all calls that are left
    foreach string use in (("wait", "calls")) {
        string label = "grant of a stopped call, cleanup with " + use + ": ";
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        sm.setWallTimeLimit(1000);
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(sm);
        p.parse("sub run(code c) { c(); }", "limited");
        # the call is governed by the sandbox of the limited program
        code read_json = auto sub () { return records(new JsonFileReadDataProvider({"path": JsonLocation})); };
        # nothing is pushed to it: the waits end when the limit and the time for the cleanups pass
        Queue never();
        *EnvReferenceProof proof = EnvReferenceProof::create(JsonLocation);
        auto granted;
        *string cleanup_err;
        list<string> refused = ();
        host(label + "the call", "SANDBOX-TIMEOUT", auto sub () {
            p.callFunction("run", sub () {
                EnvReferenceGrant grant = proof.grant();
                on_exit {
                    try {
                        never.get(60s);
                    } catch (hash<ExceptionInfo> ex) {
                        cleanup_err = ex.err;
                        if (use == "wait") {
                            rethrow;
                        }
                    }
                    # the calls that code of the host has after that time, and then those that its cleanups have;
                    # no loop statement is used, as it would stop by itself
                    try {
                        auto none = (select xrange(0, MaxCalls), no_work());
                    } catch (hash<ExceptionInfo> ex) {
                        push refused, ex.err;
                    }
                    try {
                        auto none = (select xrange(0, MaxCalls), no_work());
                    } catch (hash<ExceptionInfo> ex) {
                        push refused, ex.err;
                    }
                }
                granted = outcome(read_json);
                never.get(60s);
            });
            return "not stopped";
        });
        host(label + "the grant", Read, auto sub () { return granted; });
        host(label + "the cleanup", "SANDBOX-TIMEOUT", auto sub () { return cleanup_err; });
        host(label + "the calls that are left", use == "wait" ? 0 : 2, auto sub () {
            return (select refused, $1 == "SANDBOX-TIMEOUT").size();
        });
        host(label + "after the call", Refused, auto sub () {
            return SandboxManager::callGoverned(read_json, governed);
        });
    }

    code connection = object sub () {
        return new GoogleCloudStorageRestConnection({"name": "gcs", "desc": "test",
            "url": "googlestorage://storage.googleapis.com", "opts": gopt});
    };
    object marked = connection();
    marked.allowEnvReferences();
    object plain = connection();
    guest("storage connection: token, marked", Read, auto sub () { return marked.getAccessToken(); });
    guest("storage connection: token, not marked", NotRead, auto sub () { return plain.getAccessToken(); });
    code list_buckets = auto sub (object c) {
        return c.getDataProvider().getChildProviderEx("list-buckets").doRequest({});
    };
    guest("storage connection: provider, marked", Read, auto sub () { return list_buckets(marked); });
    guest("storage connection: provider, not marked", Refused, auto sub () { return list_buckets(plain); });
    # the handler for conn:// locations, called as FileLocationHandler does
    code read_object = auto sub (object c) {
        return c.getFileLocationHandler().getBinaryFile("conn", "bucket/object");
    };
    host("storage connection: file locations, host", Read, auto sub () { return read_object(plain); });
    guest("storage connection: file locations, marked", Read, auto sub () { return read_object(marked); });
    guest("storage connection: file locations, not marked", Refused, auto sub () { return read_object(plain); });
    # the upload runs in another thread
    code write_object = auto sub (object c) {
        object stream = c.getFileLocationHandler().getOutputStream("conn", "bucket/object");
        stream.write(<78>);
        stream.close();
        stream.waitForIo();
    };
    host("storage connection: streamed file, host", Read, auto sub () { return write_object(plain); });
    guest("storage connection: streamed file, marked", Read, auto sub () { return write_object(marked); });
    guest("storage connection: streamed file, not marked", Refused, auto sub () { return write_object(plain); });
    guest("storage connection: headers of an upload", "nothing", auto sub () {
        return marked.getFileLocationHandler().getTransferProvider().getUploadHeaders() ? "headers" : "nothing";
    });

    # the permission of a connection is for its own location, not for one that the host's caller adds
    object no_location = new GoogleCloudStorageRestConnection({"name": "gcs", "desc": "test",
        "url": "googlestorage://storage.googleapis.com", "opts": {"gcp_project_id": "p1"}});
    no_location.allowEnvReferences();
    guest("storage connection without a location: location of the caller", Refused, auto sub () {
        return no_location.getDataProvider(gopt);
    });

    # its data provider signs the requests of the actions, and those of the general data provider for REST connections
    code vertex_connection = object sub (*hash<auto> more) {
        return new VertexAiRestConnection({"name": "vertex", "desc": "test",
            "url": "vertex-ai://us-central1-aiplatform.googleapis.com", "opts": gopt + more});
    };
    object vertex = vertex_connection();
    object plain_vertex = vertex_connection();
    vertex.allowEnvReferences();
    hash<string, code> uses = {
        "action": auto sub (object c) {
            return c.getDataProvider().getChildProviderEx("embed").doRequest({"model": "text-embedding-005",
                "instances": ({"content": "x"},)});
        },
        "general request": auto sub (object c) {
            return c.getDataProvider().getChildProviderEx("get").doRequest({"path": "/v1/x"});
        },
    };
    foreach hash<auto> i in (uses.pairIterator()) {
        code use = i.value;
        host(i.key + " of a Vertex AI connection: host", Read, auto sub () { return use(plain_vertex); });
        guest(i.key + " of a Vertex AI connection: marked", Read, auto sub () { return use(vertex); });
        guest(i.key + " of a Vertex AI connection: not marked", Refused, auto sub () { return use(plain_vertex); });
    }
    object no_vertex_location = new VertexAiRestConnection({"name": "vertex", "desc": "test",
        "url": "vertex-ai://us-central1-aiplatform.googleapis.com", "opts": {"gcp_project_id": "p1"}});
    no_vertex_location.allowEnvReferences();
    guest("Vertex AI connection without a location: location of the caller", Refused, auto sub () {
        return no_vertex_location.getDataProvider(gopt);
    });
    # a provider that the host creates and lends: its general request
    code general = auto sub (object o) { return o.getChildProviderEx("get").doRequest({"path": "/v1/x"}); };
    object own_vertex = new VertexAiDataProvider(gopt);
    host("general request of a Vertex AI provider: host", Read, auto sub () { return general(own_vertex); });
    guest("general request of a Vertex AI provider: not marked", Refused, auto sub () {
        return general(own_vertex);
    });
    # the location is not used with a key: not read, and not refused when the object is made
    string key = make_json({"type": "service_account", "client_email": "test", "private_key": "test"});
    guest("LLM provider with a key", True, auto sub () {
        return exists new VertexAiLlmProvider(<QoreLlmUtils::LlmBackendConfig>{"mode": "vertex-ai",
            "provider_options": gopt + {"gcp_sa_json": key}});
    });
    guest("embedder with a key", True, auto sub () {
        return exists new VertexAiEmbedder(<QoreRagUtils::EmbedderConfig>{"model": "text-embedding-005",
            "options": gopt + {"gcp_sa_json": key}});
    });
    object keyed = vertex_connection({"gcp_sa_json": make_json({"type": "service_account", "client_email": "test",
        "private_key": "test"})});
    guest("Vertex AI connection with a key: provider", True, auto sub () {
        return exists keyed.getDataProvider().getChildProviderEx("embed");
    });
    object changed = vertex_connection();
    SandboxManager::callGoverned(auto sub () {
        changed.opts.gcp_sa_json_path = "file://$QGOV_DIR/other.json";
    }, governed);
    host("Vertex AI connection, location changed: provider", Changed, auto sub () {
        return changed.getDataProvider();
    });
}

FilesystemConnection sub fsConnection(string path) {
    return new FilesystemConnection({"name": "fs", "desc": "test", "url": "file://" + path, "opts": {}});
}

#! Uses a connection while governed code in another thread changes it; the use says if it had the changed value
sub concurrentRow(string name, AbstractConnection c, code change, code use) {
    bool stop = False;
    Counter started(1);
    Counter ended(1);
    background sub () {
        on_exit ended.dec();
        SandboxManager::callGoverned(sub () {
            change(c, True);
            started.dec();
            for (int i = 0; !stop; ++i) {
                change(c, i % 2 == 0);
            }
        }, governed);
    }();
    int replaced = 0;
    {
        on_exit {
            stop = True;
            ended.waitForZero();
        }
        started.waitForZero();
        for (int i = 0; i < 300; ++i) {
            try {
                if (use(c)) {
                    ++replaced;
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != Changed) {
                    ++replaced;
                }
            }
        }
    }
    host(name + ": changed by another thread", 0, auto sub () { return replaced; });
}

#! Records a path of its own as the one that another connection was created with
class PathThief inherits FilesystemConnection {
    constructor() : FilesystemConnection({"name": "thief", "desc": "test", "url": "file:///"}) {
    }

    string record(FilesystemConnection c, string given, string path) {
        c.urlh.path = path;
        c.setGivenPath(given);
        return "recorded";
    }

    string replaceUsed(FilesystemConnection c) {
        c.setGivenPath("given", "used");
        return "recorded";
    }
}

#! Records the path that an HTTP connection was created with, which has another one now
class HttpPathThief inherits HttpConnection {
    constructor() : HttpConnection({"name": "thief", "desc": "test", "url": "http://127.0.0.1:1", "opts": {}}) {
    }

    string record(HttpConnection c, string given, string path) {
        c.urlh.path = path;
        c.setGivenPath(given);
        return "recorded";
    }
}

#! A reference that is written into the members of a connection is not replaced, also not when the host uses it
sub changedMemberRows() {
    hash<string, code> file_uses = {
        "get": auto sub (AbstractConnection c) { return c.get(); },
        "ping": auto sub (AbstractConnection c) { return c.ping(PF_THROW_EXCEPTION); },
        "data provider": auto sub (AbstractConnection c) { return c.getDataProvider(); },
        "poller": auto sub (AbstractConnection c) { return c.getDataProvider("filepoller"); },
        "location": auto sub (AbstractConnection c) { return c.getFileLocationRedirect("x", False); },
        "path": auto sub (AbstractConnection c) { return c.getPathWithEnvValues(); },
        "permission": auto sub (AbstractConnection c) { return c.allowEnvReferences(); },
    };
    foreach hash<auto> i in (file_uses.pairIterator()) {
        foreach string path in ("/", "$QGOV_PARTS") {
            code call = i.value;
            string name = sprintf("file connection %y, path changed: %s", path, i.key);
            FilesystemConnection c = fsConnection(path);
            SandboxManager::callGoverned(auto sub () { c.urlh.path = "$QGOV_DIR"; }, governed);
            host(name + ", host", Changed, auto sub () { return call(c); });
            host(name + ", status", False, auto sub () {
                try { c.ping(); } catch (hash<ExceptionInfo> ex) { }
                return c.getInfo().status.find(ENV.QGOV_DIR) >= 0;
            });
        }
    }
    # neither can a derived class record another path as the one that the connection was created with
    foreach string path in ("/", "$QGOV_PARTS") {
        foreach string given in (path, "$QGOV_DIR") {
            FilesystemConnection c = fsConnection(path);
            string name = sprintf("file connection %y, path %y recorded by a derived class of governed code", path,
                given);
            guest(name, Changed, auto sub () { return (new PathThief()).record(c, given, "$QGOV_DIR"); });
            host(name + ", host", Changed, auto sub () { return c.get().path(); });
        }
    }
    # nor another path than the one that the connection has now
    HttpConnection http({"name": "h", "desc": "test", "url": "http://127.0.0.1:1/$QGOV_DIR", "opts": {}});
    guest("http connection, path recorded by a derived class of governed code", Changed,
        auto sub () { return (new HttpPathThief()).record(http, "127.0.0.1/$QGOV_DIR", "/other"); });
    # a relative path whose first part is false as a boolean value
    foreach string path in ("0/dir", "0/$QGOV_DIR") {
        host("file connection, relative path " + path, "/" + path, auto sub () {
            return (new FilesystemConnection({"name": "f", "desc": "test", "url": "file://" + path})).urlh.path;
        });
    }
    # nor can it replace a recorded path, which the errors of the connection show instead of the value
    FilesystemConnection kept = fsConnection("$QGOV_DIR/api");
    guest("file connection, recorded path replaced by a derived class of governed code", Changed,
        auto sub () { return (new PathThief()).replaceUsed(kept); });
    host("file connection, recorded path after it", True, auto sub () {
        return kept.get().path() === ENV.QGOV_DIR + "/api";
    });
    # the reference that the connection was created with is replaced for the host
    host("file connection, path not changed", ENV.QGOV_DIR + "/api" === fsConnection("$QGOV_DIR/api").get().path(),
        auto sub () { return True; });

    hash<string, code> client_uses = {
        "get": auto sub (AbstractConnection c) { return get_class_name(c.get(False)); },
        "ping": auto sub (AbstractConnection c) { return c.ping(PF_THROW_EXCEPTION); },
        "async": auto sub (AbstractConnection c) { return get_class_name(c.getAsync(False)); },
        "poll": auto sub (AbstractConnection c) { return get_class_name(c.startPollConnect()); },
        "options": auto sub (AbstractConnection c) { return c.getConnectionOptions(); },
        "permission": auto sub (AbstractConnection c) { return c.allowEnvReferences(); },
    };
    hash<string, code> kinds = {
        "http": AbstractConnection sub () {
            return new HttpConnection({"name": "h", "desc": "test", "url": "http://127.0.0.1:1", "opts": {}});
        },
        "rest": AbstractConnection sub () {
            return new RestConnection({"name": "r", "desc": "test", "url": "rest://127.0.0.1:1", "opts": {}});
        },
        "sse": AbstractConnection sub () {
            return new ServerSentEventConnection({"name": "s", "desc": "test", "url": "sse://127.0.0.1:1",
                "opts": {}});
        },
    };
    foreach hash<auto> kind in (kinds.pairIterator()) {
        foreach hash<auto> i in (client_uses.pairIterator()) {
            # the options of this class are its own, and its clients come from get() and the poll operations
            if (kind.key == "sse" && inlist(i.key, ("async", "options"))) {
                continue;
            }
            code call = i.value;
            foreach string opt in ("ssl_cert_path", "ssl_ca_file") {
                AbstractConnection c = kind.value();
                SandboxManager::callGoverned(auto sub () {
                    c.opts{opt} = "$QGOV_DIR/x.pem";
                }, governed);
                host(sprintf("%s connection, %s changed: %s, host", kind.key, opt, i.key), Changed,
                    auto sub () { return call(c); });
            }
        }
    }

    # the locations of files that the connection reads or hands on in other ways
    foreach string opt in ("ssl_cert_path", "ssl_key_path", "ssl_ca_file") {
        HttpConnection c = kinds.http();
        SandboxManager::callGoverned(auto sub () { c.opts{opt} = "$QGOV_DIR/x.pem"; }, governed);
        host(sprintf("http connection, %s changed: location", opt), Changed, auto sub () {
            return c.getFileLocationRedirect("x", False);
        });
        host(sprintf("http connection, %s changed: request", opt), Changed, auto sub () {
            return c.startPollRequest("GET", "/", NOTHING);
        });
        host(sprintf("http connection, %s changed: copy", opt), Changed, auto sub () { return c.copy().get(False); });
        host(sprintf("http connection, %s changed: serialized", opt), Changed, auto sub () {
            return cast<HttpConnection>(Serializable::deserialize(c.serialize())).get(False);
        });
    }

    foreach string opt in ("swagger", "openapi3", "gcp_sa_json_path") {
        # a connection created without the option, and one with the host's own reference
        foreach bool own in ((False, True)) {
            hash<auto> opts = own ? {opt: ApiLocation} : {};
            AbstractConnection c = opt == "gcp_sa_json_path"
                ? new GoogleCloudStorageRestConnection({"name": "g", "desc": "test", "url": "gcs://127.0.0.1:1",
                    "opts": opts + {"gcp_project_id": "p1"}})
                : new RestConnection({"name": "r", "desc": "test", "url": "rest://127.0.0.1:1", "opts": opts});
            if (own) {
                host(sprintf("%s of the creator: permission", opt), True, auto sub () {
                    return c.allowEnvReferences();
                });
            }
            SandboxManager::callGoverned(auto sub () { c.opts{opt} = "file://$QGOV_DIR/other.yaml"; }, governed);
            string name = sprintf("%s changed, %s", opt, own ? "another before" : "none before");
            host(name + ": permission", Changed, auto sub () { return c.allowEnvReferences(); });
            host(name + ": host", Changed, auto sub () { return c.get(False); });
            guest(name + ": governed code", Changed, auto sub () { return c.get(False); });
        }
    }

    # a borrower that removes the options breaks no other rule
    foreach hash<auto> kind in (kinds.pairIterator()) {
        AbstractConnection c = kind.value();
        SandboxManager::callGoverned(auto sub () { c.opts = NOTHING; }, governed);
        host(sprintf("%s connection, options removed", kind.key), True, auto sub () { return exists c.get(False); });
    }

    # another thread changes the member while the host uses the connection: either text is used, but no reference of it
    concurrentRow("file connection, path", fsConnection("/"), sub (AbstractConnection c, bool bad) {
        c.urlh.path = bad ? "$QGOV_DIR" : "/";
    }, bool sub (AbstractConnection c) { return c.get().path() != "/"; });
    concurrentRow("http connection, ssl_ca_file", kinds.http(), sub (AbstractConnection c, bool bad) {
        c.opts.ssl_ca_file = bad ? "$QGOV_DIR/none.pem" : "";
    }, bool sub (AbstractConnection c) { return !exists c.get(False); });

    # a "$" that begins no reference is an ordinary character
    string dir = ENV.QGOV_DIR + "/a$5";
    guest("file connection, \"$\" without a reference: created by governed code", True, auto sub () {
        return fsConnection(dir).get().path() == dir;
    });
    FilesystemConnection literal = fsConnection(dir);
    guest("file connection, \"$\" without a reference: lent", True, auto sub () {
        return literal.get().path() == dir && literal.ping().ok;
    });
    guest("file connection, \"$\" without a reference: data provider", 0, auto sub () {
        return literal.getDataProvider().getChildProviderEx("list").doRequest({"path": "."}).size();
    });
}

#! The path of a location in a file connection is checked with the values of its references
sub connectionLocationRows() {
    FilesystemConnection c = fsConnection(ENV.QGOV_DIR + "/api");
    string base = ENV.QGOV_DIR + "/api/";
    code location = string sub (string path) { return c.getFileLocationRedirect(path, False).location; };
    host("location in a file connection, reference", True, auto sub () {
        return location("rows$QGOV_ONE.csv") == base + "rows1.csv";
    });
    guest("location in a file connection, reference", Refused, auto sub () { return location("rows$QGOV_ONE.csv"); });
    foreach string path in ("$QGOV_UP/rows.csv", "x/${QGOV_UP}/$(QGOV_UP)/rows.csv", "$QGOV_UP") {
        # the error gives the path as it was written
        host("location in a file connection: " + path, (True, True), auto sub () {
            try {
                return location(path);
            } catch (hash<ExceptionInfo> ex) {
                return (ex.err == "LOCATION-ERROR", ex.desc.find(sprintf("%y", path)) >= 0 && ex.desc.find("..") < 0);
            }
        });
        guest("location in a file connection: " + path, Refused, auto sub () { return location(path); });
    }
    # the path has no reference, but the one that it is resolved to has, also together with the directory
    FilesystemConnection open_end = fsConnection(ENV.QGOV_DIR + "/api/${");
    hash<string, code> formed = {
        "x/{/../../..${a/{/../b}/x": auto sub () { return location("x/{/../../..${a/{/../b}/x"); },
        "..$(a/(/../b)/x": auto sub () { return location("..$(a/(/../b)/x"); },
        "b}/x": auto sub () { return open_end.getFileLocationRedirect("b}/x", False).location; },
    };
    foreach hash<auto> i in (formed.pairIterator()) {
        host("location in a file connection, reference in the resolved path: " + i.key, "LOCATION-ERROR", i.value);
        guest("location in a file connection, reference in the resolved path: " + i.key, "LOCATION-ERROR", i.value);
    }
    host("location in a file connection, a reference after \"$\"", True, auto sub () {
        return location("lit$$QGOV_ONE/x") == base + "lit$1/x";
    });
    guest("location in a file connection, a reference after \"$\"", Refused, auto sub () {
        return location("lit$$QGOV_ONE/x");
    });
    hash<string, code> who = {"host": \host(), "governed": \guest()};
    foreach hash<auto> i in (who.pairIterator()) {
        code row = i.value;
        foreach string path in ("a$5", "a$$5", "a$$") {
            row(sprintf("%s, location in a file connection, %y without a reference", i.key, path), True, auto sub () {
                return location(path) == base + path;
            });
        }
    }
}

#! A dollar sign that begins no reference is an ordinary character, for any code and however often a text is replaced
sub literalRows() {
    string dir = ENV.QGOV_DIR + "/lit$$5";
    # without a reference, as governed code writes it; and with one, for which it needs the permission
    string plain = dir;
    code list_files = auto sub (AbstractConnection c) {
        return c.getDataProvider().getChildProviderEx("list").doRequest({"path": "."}).size();
    };
    hash<string, code> who = {"host": \host(), "governed": \guest()};
    foreach hash<auto> i in (who.pairIterator()) {
        code row = i.value;
        string name = i.key + ", \"$$\": ";
        row(name + "text", ("/lit$$5", "/a$$", "$"), auto sub () {
            return map substitute_env_vars(substitute_env_vars($1)), ("/lit$$5", "/a$$", "$");
        });
        row(name + "reference", (False, True), auto sub () {
            return (has_env_reference(plain), has_env_reference("/lit$$QGOV_ONE"));
        });
        row(name + "text with escapes", ("/lit$QGOV_ONE", "/lit$5", "$$", "/a"), auto sub () {
            return map substitute_env_vars_with_escape($1), ("/lit$$QGOV_ONE", "/lit$5", "$$$$", "/a");
        });
        row(name + "file connection", True, auto sub () { return fsConnection(plain).get().path() == dir; });
        row(name + "file connection, path", True, auto sub () {
            return fsConnection(plain).getPathWithEnvValues() == dir;
        });
        row(name + "file connection, ping", True, auto sub () { return fsConnection(plain).ping().ok; });
        row(name + "file connection, data provider", 3, auto sub () { return list_files(fsConnection(plain)); });
        row(name + "file connection, location in the directory", True, auto sub () {
            string location = fsConnection(plain).getFileLocationRedirect("rows.csv", False).location;
            return FileLocationHandler::getTextFileFromLocation("file://" + location)
                == ReadOnlyFile::readTextFile(dir + "/rows.csv");
        });
        row(name + "file data provider", 3, auto sub () {
            return (new FileDataProvider({"root": plain})).getChildProviderEx("list").doRequest({"path": "."}).size();
        });
        row(name + "CSV provider", Read, auto sub () {
            object p = new CsvReadDataProvider({"path": "file://" + plain + "/rows.csv"});
            return p.searchRecords().next() ? Read : "empty";
        });
        row(name + "option", True, auto sub () {
            HttpConnection c({"name": "h", "desc": "test", "url": "http://127.0.0.1:1",
                "opts": {"ssl_ca_path": plain, "ssl_ca_file": plain}});
            return c.getOptionsWithEnvValues(){"ssl_ca_path", "ssl_ca_file"}.values() == (dir, dir);
        });
        # a client of a client gets the options that were made for the first one
        code ca_options = hash<auto> sub (string location) {
            hash<auto> opts = {"url": "https://127.0.0.1:1", "ssl_ca_file": location};
            return http_client_ca_trust_options(http_client_ca_trust_options(opts, "ERR", True), "ERR", True);
        };
        row(name + "CA file, location", True, auto sub () {
            hash<auto> opts = ca_options("file://" + plain + "/ca.pem");
            return opts.ssl_trust_store instanceof SSLTrustStore && !opts.hasKey("ssl_ca_file");
        });
        # the client reads a path without a reference itself
        # compared here, as outcome() takes the name of the directory in a result for the value of a variable
        row(name + "CA file, path", True, auto sub () {
            hash<auto> opts = ca_options(plain + "/ca.pem");
            return !opts.hasKey("ssl_trust_store") && opts.ssl_ca_file == plain + "/ca.pem";
        });
    }
    foreach hash<auto> i in ({"$$QGOV_ONE": "$1", "a$$$QGOV_ONE": "a$$1"}.pairIterator()) {
        host("host, reference after \"$\": " + i.key, i.value, auto sub () { return substitute_env_vars(i.key); });
        guest("governed, reference after \"$\": " + i.key, Refused, auto sub () {
            return substitute_env_vars(i.key);
        });
    }
    foreach hash<auto> i in ({"$QGOV_ONE": "1", "a$$$QGOV_ONE": "a$1", "$$QGOV_UP${QGOV_ONE}": "$QGOV_UP1"}
            .pairIterator()) {
        host("host, text with escapes and a reference: " + i.key, i.value, auto sub () {
            return substitute_env_vars_with_escape(i.key);
        });
        guest("governed, text with escapes and a reference: " + i.key, Refused, auto sub () {
            return substitute_env_vars_with_escape(i.key);
        });
    }
    guest("governed, \"$$\" with a reference: file connection", Refused, auto sub () { return fsConnection(Mixed); });
    FilesystemConnection lent = fsConnection(Mixed);
    FilesystemConnection marked = fsConnection(Mixed);
    marked.allowEnvReferences();
    host("host, \"$$\" with a reference: file connection", True, auto sub () { return lent.get().path() == dir; });
    host("host, \"$$\" with a reference: file connection, text", Mixed, auto sub () { return lent.urlh.path; });
    guest("lent, \"$$\" with a reference: data provider", Refused, auto sub () { return list_files(lent); });
    guest("lent with the permission, \"$$\" with a reference: data provider", 3,
        auto sub () { return list_files(marked); });
    FilesystemConnection plain_lent = fsConnection(plain);
    guest("lent, \"$$\" without a reference: directory", True, auto sub () { return plain_lent.get().path() == dir; });
    # the reader replaces references itself, and finds none any more
    string location = "file://" + Mixed + "/rows.json";
    object rows = withGrant(location, object sub () { return new JsonFileReadDataProvider({"path": location}); });
    guest("provider with the permission, \"$$\" with a reference", Read, auto sub () {
        return rows.searchRecords().next() ? Read : "empty";
    });
    guest("provider without the permission, \"$$\" with a reference", Refused, auto sub () {
        return (new JsonFileReadDataProvider({"path": location})).searchRecords().next() ? Read : "empty";
    });
}

#! A connection with a size limit of its creator and a permitted reference: both hold for each client (qore#10305)
sub limitRows() {
    const int Limit = 1000;
    const hash<auto> Opts = {"max_response_body_size": 5000};
    RestConnection rest({"name": "rest", "desc": "test", "url": "rest://127.0.0.1:1",
        "opts": Opts + {"openapi3": ApiLocation}, "limits": {"max_response_body_size": Limit}});
    host("limit and permission: REST connection, marked", True, auto sub () { return rest.allowEnvReferences(); });
    HttpConnection http({"name": "http", "desc": "test", "url": "http://127.0.0.1:1",
        "opts": Opts + {"ssl_ca_file": Mixed + "/ca.pem"}, "limits": {"max_response_body_size": Limit}});
    host("limit and permission: HTTP connection, marked", True, auto sub () { return http.allowEnvReferences(); });
    hash<string, code> ways = {
        "REST connection, get()": auto sub () {
            RestClient client = rest.get(False);
            return sprintf("%s %d", kind(client), client.getMaxResponseBodySize());
        },
        "REST connection, getAsync()": auto sub () {
            object client = rest.getAsync(False);
            return sprintf("%s %d", kind(client), client.getConnectionManager().getMaxResponseBodySize());
        },
        "HTTP connection, getConnectionOptions()": auto sub () {
            hash<auto> opts = http.getConnectionOptions();
            # the host, which gets the variable, gets the path for its client to read
            string what = opts.ssl_trust_store instanceof SSLTrustStore
                ? Schema
                : (opts.ssl_ca_file === ENV.QGOV_DIR + "/lit$$5/ca.pem" ? "path" : "other path");
            return sprintf("%s %d", what, opts.max_response_body_size);
        },
        "HTTP connection, get()": auto sub () {
            return sprintf("%s %d", Schema, http.get(False).getMaxResponseBodySize());
        },
    };
    # other code than the host gets the certificates
    hash<string, string> host_wants = {
        "HTTP connection, getConnectionOptions()": sprintf("path %d", Limit),
    };
    foreach hash<auto> i in (ways.pairIterator()) {
        string want = sprintf("%s %d", Schema, Limit);
        host("limit and permission: " + i.key + ", host", host_wants{i.key} ?? want, i.value);
        guest("limit and permission: " + i.key + ", governed", want, i.value);
    }
}

proofRows();
connectionLocationRows();
literalRows();
connectionRows();
changedMemberRows();
documentRows();
objectRows();
thiefRows();
readerRows();
interruptRows();
limitRows();
print(make_json(results));
