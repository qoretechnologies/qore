#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# DebugCredentials.q Copyright (C) 2026 Qore Technologies, s.r.o.
#
# the fixture of DebugCredentials.qtest (qore#9180): it runs code paths whose @debug statements write output, with
# fake credentials, and prints everything that they write, to stdout or to a logger; it must run with --enable-debug
# and with the module sources first in the module path (QORE_MODULE_DIR), as the test runs it: a compiled module
# (*.qmod), which the module loader prefers to the sources in the same directory, has no @debug code in a Release
# build, so the fixture does not name a module directory of its own

%modern

%requires ../../TestConnectionCount.qm
%requires Logger
%requires json
%requires DbDataProvider
%requires RedisDataProvider
%requires YamlRpcClient
%requires DataStreamClient
%requires HttpServer
%requires Connect
%requires ChargebeeDataProvider
%requires Cin7CoreDataProvider
%requires CustomerIoDataProvider
%requires JotformDataProvider
%requires LinearDataProvider
%requires MailgunDataProvider
%requires ShipStationDataProvider
%requires ShippoDataProvider
%requires UnleashedDataProvider
%requires WaveDataProvider
%requires McpServerHandler
%requires McpClient
%requires McpClientDataProvider
%requires ../../RefusedQuicPort.qm

#! the fake credential; no real credential is ever used
const Secret = "Fake9180Secret";

#! a string value under a key that is not sensitive, whose text names a credential: masking finds it in the text
const SecretText = "token=" + Secret;

#! the response of the fake REST server: credentials under sensitive keys, in every shape that the providers read
const RestResponse = {
    "responseCode": 200,
    "id": "1",
    "token": Secret,
    "content": {"id": "1", "token": Secret},
    "data": {"token": Secret},
};

#! returns a logger that writes every message to stdout
Logger sub stdout_logger() {
    Logger logger("debug-credentials", LoggerLevel::getLevelAll());
    LoggerAppenderStdOut appender("stdout", new LoggerLayoutPattern("log: %m%n"));
    appender.open();
    logger.addAppender(appender);
    return logger;
}

#! holds a port on the local host where nothing listens for the duration of the script
RefusedTcpPort closed_refused();
on_exit closed_refused.close();

#! returns the held port on the local host where nothing listens
int sub closed_port() {
    return closed_refused.port;
}

#! an appender that raises an exception on a message that matches its pattern, so that the code that logs it stops
#! there
class StopAppender inherits LoggerAppenderWithLayout {
    private {
        string pattern;
    }

    constructor(string pattern) : LoggerAppenderWithLayout("stop", new LoggerLayoutPattern("%m")) {
        self.pattern = pattern;
        open();
    }

    processEventImpl(int type, auto params) {
        if (type == EVENT_LOG && regex(params, pattern)) {
            throw "TEST-STOP", sprintf("stopped at %y", params);
        }
    }
}

#! returns a logger that writes every message to stdout and then stops the code on a message that matches the pattern
Logger sub stopping_stdout_logger(string pattern) {
    Logger logger = stdout_logger();
    logger.addAppender(new StopAppender(pattern));
    return logger;
}

#! runs the code, printing the error that it raises, if any
sub run(string label, code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", label, ex.err);
    }
}

#! the fake REST server: it answers every request with RestResponse
class RestHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return makeResponse(200, make_json(RestResponse), {"Content-Type": MimeTypeJson});
    }
}

#! the fake MCP server: its tool returns the fake credentials
class TestMcpServer inherits McpServerHandler {
    constructor(LoggerInterface logger) : McpServerHandler(logger, new PermissiveAuthenticator()) {
        registerTool("secret", "Returns credentials", NOTHING, hash<auto> sub (*hash<auto> args) {
            return {"password": Secret, "note": SecretText};
        });
    }
}

#! a listener for a direct call of a request handler
class TestListener inherits HttpListenerInterface {
    log(string fmt, ...) {
    }

    logError(string fmt, ...) {
    }

    addUserThreadContext(hash<auto> uctx) {
    }

    auto removeUserThreadContext(*string k) {
    }
}

# the providers below can set their own logger: the providers of these modules give their logger to their REST client
class TestChargebee inherits ChargebeeDataProvider::ChargebeeCouponsDataProvider {
    constructor(ChargebeeRestClient::ChargebeeRestClientIo rest) : ChargebeeCouponsDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestCin7Core inherits Cin7CoreDataProvider::Cin7CoreCustomersDataProvider {
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreCustomersDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }

    search(hash<auto> search_options) {
        searchRecordsImpl(NOTHING, search_options);
    }
}

class TestCustomerIo inherits CustomerIoDataProvider::CustomerIoTrackEventDataProvider {
    constructor(CustomerIoRestClient::CustomerIoRestClientIo rest, RestClientIo::RestClientIo track)
            : CustomerIoTrackEventDataProvider(rest) {
        track_rest = track;
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestJotformForms inherits JotformDataProvider::JotformFormsDataProvider {
    constructor(JotformRestClient::JotformRestClientIo rest) : JotformFormsDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }

    search(hash<auto> search_options) {
        searchRecordsImpl(NOTHING, search_options);
    }
}

class TestJotformSubmissions inherits JotformDataProvider::JotformFormSubmissionsDataProvider {
    constructor(JotformRestClient::JotformRestClientIo rest) : JotformFormSubmissionsDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }

    create(hash<auto> rec) {
        createRecordImpl(rec);
    }
}

class TestLinear inherits LinearDataProvider::LinearIssuesDataProvider {
    constructor(LinearRestClient::LinearRestClientIo rest) : LinearIssuesDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestMailgun inherits MailgunDataProvider::MailgunSendEmailDataProvider {
    constructor(MailgunRestClient::MailgunRestClientIo rest) : MailgunSendEmailDataProvider(rest, "example.test") {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }

    send(hash<auto> req) {
        doRequestImpl(req);
    }
}

class TestShipStation inherits ShipStationDataProvider::ShipStationOrdersDataProvider {
    constructor(ShipStationRestClient::ShipStationRestClientIo rest) : ShipStationOrdersDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestShippo inherits ShippoDataProvider::ShippoOrdersDataProvider {
    constructor(ShippoRestClient::ShippoRestClientIo rest) : ShippoOrdersDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestUnleashed inherits UnleashedDataProvider::UnleashedProductsDataProvider {
    constructor(UnleashedRestClient::UnleashedRestClientIo rest) : UnleashedProductsDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

class TestWave inherits WaveDataProvider::WaveCustomersDataProvider {
    constructor(WaveRestClient::WaveRestClientIo rest) : WaveCustomersDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

#! a fake Redis server for one connection: it answers each command, and GET with the fake credential
sub redis_server(Socket server, Counter done) {
    on_exit done.dec();
    Socket s = server.accept(30s);
    string buf;
    while (True) {
        *string chunk;
        try {
            chunk = s.recv(-1, 30s);
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
        if (!chunk.val()) {
            break;
        }
        buf += chunk;
        # every complete command in the buffer: *N\r\n followed by N times $L\r\n<data>\r\n
        while (*list<string> cmd = take_redis_command(\buf)) {
            if (cmd[0].upr() == "GET") {
                s.send(sprintf("$%d\r\n%s\r\n", Secret.size(), Secret));
            } else {
                s.send("+OK\r\n");
            }
        }
    }
}

#! removes and returns the first complete command in the buffer, if any
*list<string> sub take_redis_command(reference<string> buf) {
    int pos = 0;
    *string line = take_line(buf, \pos);
    if (!exists line) {
        return;
    }
    @assert(line =~ /^\*/);
    int n = line.substr(1).toInt();
    list<string> cmd = ();
    for (int i = 0; i < n; ++i) {
        *string len_line = take_line(buf, \pos);
        if (!exists len_line) {
            return;
        }
        int len = len_line.substr(1).toInt();
        if (buf.size() < pos + len + 2) {
            return;
        }
        cmd += buf.substr(pos, len);
        pos += len + 2;
    }
    splice buf, 0, pos;
    return cmd;
}

#! returns the line at the position, moving the position after it, if the buffer has all of it
*string sub take_line(string buf, reference<int> pos) {
    int end = buf.find("\r\n", pos);
    if (end < 0) {
        return;
    }
    string line = buf.substr(pos, end - pos);
    pos = end + 2;
    return line;
}

#! a fake HTTP server for one request: it answers with a YAML body that has the fake credential
sub http_server(Socket server, Counter done) {
    on_exit done.dec();
    Socket s = TestConnectionCount::acceptOwn(server, 30s);
    hash<auto> hdr = s.readHTTPHeader(30s);
    if (int len = hdr."content-length".toInt()) {
        s.recv(len, 30s);
    }
    string body = sprintf("{token: %s}", Secret);
    s.send(sprintf("HTTP/1.1 200 OK\r\nContent-Type: application/x-yaml\r\nContent-Length: %d\r\n"
        "Connection: close\r\n\r\n%s", body.size(), body));
}

# 1: a datasource connection with a password in its URL (the path of the report of qore#9180); no connection is made:
# the drivers are binary modules that a host may not have
printf("== datasource\n");
run("datasource", sub () {
    DatasourceConnection conn("ds-9180", "test", sprintf("db://pgsql:fakeuser/%s@nodb%%127.0.0.1:%d", Secret,
        closed_port()));
    printf("safe url: %s\n", conn.getSafeUrl());
    conn.getInfo();
});

# 2: a Redis client that authenticates, sets and gets a value
printf("== redis\n");
{
    Socket server();
    server.bind("127.0.0.1:0", True);
    server.listen();
    Counter done(1);
    background redis_server(server, done);
    RedisClient redis({
        "host": "127.0.0.1",
        "port": server.getSocketInfo().port,
        "username": "fakeuser",
        "password": Secret,
        "no_connect": True,
    });
    redis.setLogger(stdout_logger());
    redis.connect();
    redis.command("SET", "key", Secret);
    printf("got the value: %y\n", redis.command("GET", "key") == Secret);
    redis.disconnect();
    done.waitForZero();
}

# 3: a YAML-RPC call with a credential argument, to a target with a credential in its query
printf("== yamlrpc\n");
{
    Socket server();
    server.bind("127.0.0.1:0", True);
    server.listen();
    Counter done(1);
    background http_server(server, done);
    YamlRpcClient client({"url": sprintf("http://127.0.0.1:%d/RPC2?token=%s", server.getSocketInfo().port,
        Secret)});
    hash<auto> rv = client.callArgs("login", ("fakeuser", Secret));
    printf("got the response: %y\n", rv.token == Secret);
    done.waitForZero();
}

# 4: DataStream requests to a target with a credential in its query
printf("== datastream\n");
{
    DataStreamClient client({"url": sprintf("http://127.0.0.1:%d", closed_port())}, True);
    run("send", sub () { client.sendDataStream(sub () {}, "POST", "/send?token=" + Secret); });
    run("recv", sub () { client.recvDataStream(sub (auto v) {}, sub (*string s) {}, "GET", "/recv?token=" + Secret,
        NOTHING); });
    run("sendrecv", sub () { client.sendRecvDataStream(sub () {}, sub (auto v) {}, sub (*string s) {}, "POST",
        "/sendrecv?token=" + Secret); });
}

# 5: Connect RPC requests to a target with a credential in its query
printf("== connect\n");
{
    # through the HTTP server, which gives the masked target in the request context
    HttpServer http(<HttpServerOptionInfo>{"logger": new Logger("server", LoggerLevel::getLevelError())});
    on_exit http.stop();
    Connect::ConnectHandler handler();
    handler.setDebug();
    http.setHandler("connect", "", NOTHING, handler);
    http.setDefaultHandler("connect", handler);
    int port = http.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
    HTTPClient client({"url": sprintf("http://127.0.0.1:%d", port)});
    run("server", sub () {
        hash<auto> info;
        client.send("{}", "POST", "/server/Method?token=" + Secret, {"Content-Type": "application/json"}, False,
            \info);
    });
    # called directly, with a request context without the masked target
    handler.handleRequest(new TestListener(), new Socket(), {}, {"method": "GET", "path": "/direct/Method?token="
        + Secret}, NOTHING);
}

# 6: the data providers: request parameters, bodies and responses
printf("== providers\n");
{
    HttpServer http(<HttpServerOptionInfo>{"logger": new Logger("server", LoggerLevel::getLevelError())});
    on_exit http.stop();
    http.setDefaultHandler("rest", new RestHandler());
    string url = sprintf("http://127.0.0.1:%d", http.addListener(<HttpListenerOptionInfo>{
        "node": "127.0.0.1",
        "service": 0,
    }).port);
    Logger logger = stdout_logger();
    hash<auto> body = {"user": "fakeuser", "password": Secret, "note": SecretText};
    hash<auto> params = {"user": "fakeuser", "api_key": Secret, "q": SecretText};

    printf("-- chargebee\n");
    TestChargebee chargebee(new ChargebeeRestClient::ChargebeeRestClientIo({"url": url, "site": "test",
        "api_key": "fakekey"}));
    chargebee.setProviderLogger(logger);
    run("chargebee get", sub () { chargebee.doGet("/params", params); });
    run("chargebee post", sub () { chargebee.doPost("/body", body); });

    printf("-- cin7core\n");
    TestCin7Core cin7(new Cin7CoreRestClient::Cin7CoreRestClientIo({"url": url, "account_id": "test",
        "apikey": "fakekey"}));
    cin7.setProviderLogger(logger);
    run("cin7core get", sub () { cin7.doGet("/params", params); });
    run("cin7core post", sub () { cin7.doPost("/body", body); });
    run("cin7core put", sub () { cin7.doPut("/body", body); });
    run("cin7core search", sub () { cin7.search({"Name": SecretText}); });

    printf("-- customerio\n");
    TestCustomerIo customerio(new CustomerIoRestClient::CustomerIoRestClientIo({"url": url, "token": "fakekey"}),
        new RestClientIo::RestClientIo({"url": url, "data": "json"}));
    customerio.setProviderLogger(logger);
    run("customerio get", sub () { customerio.doGet("/params", params); });
    run("customerio post", sub () { customerio.doPost("/body", body); });
    run("customerio put", sub () { customerio.doPut("/body", body); });
    run("customerio track", sub () { customerio.doTrackPost("/track", body); });
    run("customerio track put", sub () { customerio.doTrackPut("/track", body); });
    # the Track API v2 client always has the URL of the service: the logger stops the request after the debug line,
    # before the client sends it
    customerio.setTrackApiCredentials("fakesite", "fakekey");
    customerio.setProviderLogger(stopping_stdout_logger("^doTrackV2Post: "));
    run("customerio track v2", sub () { customerio.doTrackV2Post("/v2", body); });

    printf("-- jotform\n");
    JotformRestClient::JotformRestClientIo jotform_rest({"url": url, "apikey": "fakekey"});
    TestJotformForms jotform(jotform_rest);
    jotform.setProviderLogger(logger);
    run("jotform get", sub () { jotform.doGet("/params", params); });
    run("jotform post", sub () { jotform.doPost("/body", body); });
    run("jotform form", sub () { jotform.doPostFormEncoded("/form-body", body); });
    run("jotform search", sub () { jotform.search({"filter": {"q": SecretText}}); });
    TestJotformSubmissions submissions(jotform_rest);
    submissions.setProviderLogger(logger);
    run("jotform create", sub () { submissions.create({"formID": "1", "submission": body}); });

    printf("-- linear\n");
    TestLinear linear(new LinearRestClient::LinearRestClientIo({"url": url, "token": "fakekey"}));
    linear.setProviderLogger(logger);
    run("linear graphql", sub () { linear.doGraphQL("query { viewer { id } }", body); });

    printf("-- mailgun\n");
    TestMailgun mailgun(new MailgunRestClient::MailgunRestClientIo({"url": url, "apikey": "fakekey"}));
    mailgun.setProviderLogger(logger);
    run("mailgun get", sub () { mailgun.doGet("/params", params); });
    run("mailgun post", sub () { mailgun.doPost("/body", body); });
    run("mailgun put", sub () { mailgun.doPut("/body", body); });
    run("mailgun form", sub () { mailgun.doPostFormEncoded("/form-body", body); });
    run("mailgun multipart", sub () { mailgun.doPostMultipart("/multipart", body, ({"filename": "a.txt",
        "content": "hello"},)); });
    # the response of the server has credentials; the message has none: the form-encoded body is logged as text, where
    # only the values of sensitive keys can be found
    run("mailgun send", sub () { mailgun.send({"from": "a@example.test", "to": "b@example.test", "subject": "hello",
        "text": "hello"}); });

    printf("-- shipstation\n");
    TestShipStation shipstation(new ShipStationRestClient::ShipStationRestClientIo({"url": url, "api_key": "fakekey",
        "api_secret": "fakesecret"}));
    shipstation.setProviderLogger(logger);
    run("shipstation get", sub () { shipstation.doGet("/params", params); });
    run("shipstation post", sub () { shipstation.doPost("/body", body); });
    run("shipstation put", sub () { shipstation.doPut("/body", body); });

    printf("-- shippo\n");
    TestShippo shippo(new ShippoRestClient::ShippoRestClientIo({"url": url, "apikey": "fakekey"}));
    shippo.setProviderLogger(logger);
    run("shippo get", sub () { shippo.doGet("/params", params); });
    run("shippo post", sub () { shippo.doPost("/body", body); });
    run("shippo put", sub () { shippo.doPut("/body", body); });

    printf("-- unleashed\n");
    TestUnleashed unleashed(new UnleashedRestClient::UnleashedRestClientIo({"url": url, "apikey": "fakekey",
        "api_id": "fakeid"}));
    unleashed.setProviderLogger(logger);
    run("unleashed get", sub () { unleashed.doGet("/params", params); });
    run("unleashed post", sub () { unleashed.doPost("/body", body); });
    run("unleashed put", sub () { unleashed.doPut("/body", body); });

    printf("-- wave\n");
    TestWave wave(new WaveRestClient::WaveRestClientIo({"url": url, "token": "fakekey"}));
    wave.setProviderLogger(logger);
    run("wave graphql", sub () { wave.doGraphQL("query { user { id } }", body); });
}
# 7: an MCP tool whose result has credentials
printf("== mcp\n");
{
    Logger logger("mcp", LoggerLevel::getLevelError());
    HttpServer http(<HttpServerOptionInfo>{"logger": logger});
    on_exit http.stop();
    TestMcpServer server(logger);
    http.setHandler("mcp", "", MimeTypeJson, server);
    http.setDefaultHandler("mcp", server);
    int port = http.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
    McpClient client(sprintf("http://127.0.0.1:%d/mcp", port));
    on_exit client.close();
    client.initialize(<McpClientInfo>{"name": "DebugCredentials", "version": "1.0"});
    AbstractDataProvider call = (new McpClientDataProvider(client)).getChildProvider("tools").getChildProvider("call");
    run("mcp call", sub () {
        hash<auto> result = call.doRequest({"name": "secret", "arguments": {"password": Secret}});
        printf("got the tool result: %y\n", result.content[0].text.find(Secret) >= 0);
    });
}
printf("== done\n");
