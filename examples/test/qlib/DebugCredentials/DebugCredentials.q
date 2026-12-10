#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# DebugCredentials.q Copyright (C) 2026 Qore Technologies, s.r.o.
#
# the fixture of DebugCredentials.qtest (qore#9180): it runs code paths whose @debug statements write output, with
# fake credentials, and prints everything that they write, to stdout or to a logger; it must run with --enable-debug

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires Logger
%requires DbDataProvider
%requires RedisDataProvider
%requires YamlRpcClient
%requires JotformDataProvider
%requires DataStreamClient
%requires HttpServer
%requires Connect

#! the fake credential; no real credential is ever used
const Secret = "Fake9180Secret";

#! returns a logger that writes every message to stdout
Logger sub stdout_logger() {
    Logger logger("debug-credentials", LoggerLevel::getLevelAll());
    LoggerAppenderStdOut appender("stdout", new LoggerLayoutPattern("log: %m%n"));
    appender.open();
    logger.addAppender(appender);
    return logger;
}

#! a provider whose own logger can be set: the providers of the module give their logger to their REST client
class TestJotformProvider inherits JotformDataProvider::JotformFormsDataProvider {
    constructor(JotformRestClient::JotformRestClientIo rest) : JotformFormsDataProvider(rest) {
    }

    setProviderLogger(LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }
}

#! returns a port on the local host where nothing listens
int sub closed_port() {
    Socket s();
    s.bind("127.0.0.1:0", True);
    return s.getSocketInfo().port;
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
    Socket s = server.accept(30s);
    hash<auto> hdr = s.readHTTPHeader(30s);
    if (int len = hdr."content-length".toInt()) {
        s.recv(len, 30s);
    }
    string body = sprintf("{token: %s}", Secret);
    s.send(sprintf("HTTP/1.1 200 OK\r\nContent-Type: application/x-yaml\r\nContent-Length: %d\r\n"
        "Connection: close\r\n\r\n%s", body.size(), body));
}

# 1: a datasource connection with a password in its URL (the path of qore#9180)
printf("== datasource\n");
try {
    DatasourceConnection conn("ds-9180", "test", sprintf("db://pgsql:fakeuser/%s@nodb%%127.0.0.1:%d", Secret,
        closed_port()));
    printf("safe url: %s\n", conn.getSafeUrl());
    conn.getInfo();
    try {
        conn.get();
    } catch (hash<ExceptionInfo> ex) {
        printf("get: %s\n", ex.err);
    }
} catch (hash<ExceptionInfo> ex) {
    printf("datasource: %s\n", ex.err);
}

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

# 4: a data provider request with a credential in its body
printf("== jotform\n");
{
    JotformRestClient::JotformRestClientIo rest({"url": sprintf("http://127.0.0.1:%d", closed_port()),
        "apikey": "fakekey"});
    TestJotformProvider prov(rest);
    prov.setProviderLogger(stdout_logger());
    try {
        prov.doPost("/form", {"user": "fakeuser", "password": Secret});
    } catch (hash<ExceptionInfo> ex) {
        printf("post: %s\n", ex.err);
    }
}

# 5: a DataStream request to a target with a credential in its query
printf("== datastream\n");
{
    DataStreamClient client({"url": sprintf("http://127.0.0.1:%d", closed_port())}, True);
    try {
        client.sendDataStream(sub () {}, "POST", "/api?token=" + Secret);
    } catch (hash<ExceptionInfo> ex) {
        printf("datastream: %s\n", ex.err);
    }
}
# 6: a Connect RPC request to a target with a credential in its query
printf("== connect\n");
{
    HttpServer http(<HttpServerOptionInfo>{"logger": new Logger("server", LoggerLevel::getLevelError())});
    on_exit http.stop();
    Connect::ConnectHandler handler();
    handler.setDebug();
    http.setHandler("connect", "", NOTHING, handler);
    http.setDefaultHandler("connect", handler);
    int port = http.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
    HTTPClient client({"url": sprintf("http://127.0.0.1:%d", port)});
    hash<auto> info;
    try {
        client.send("{}", "POST", "/svc/Method?token=" + Secret, {"Content-Type": "application/json"}, False, \info);
    } catch (hash<ExceptionInfo> ex) {
        printf("connect: %s\n", ex.err);
    }
}
printf("== done\n");
