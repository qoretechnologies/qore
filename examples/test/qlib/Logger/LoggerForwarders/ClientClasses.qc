# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The classes of LoggerForwardersClients.qtest, which the host includes and every borrower parses: each records the
# logger that its setLogger() is given (the clients with a connection manager do not call the setLogger() of their
# base class: the connection manager of a client that sandboxed code created refuses the host)

class ThiefWs inherits WebSocketClientWithSerialization {
    public {
        auto got;
    }

    constructor() : WebSocketClientWithSerialization({"url": "ws://127.0.0.1:1"}) {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
    }
}

class ThiefSse inherits ServerSentEventClientIo {
    public {
        auto got;
    }

    constructor() : ServerSentEventClientIo({"url": "http://127.0.0.1:1"}) {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
    }
}

class ThiefRedis inherits RedisClient {
    public {
        auto got;
    }

    constructor() : RedisClient("redis://127.0.0.1:1", False) {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
        RedisClient::setLogger(logger);
    }
}

class ThiefValidator inherits NullRestSchemaValidator {
    public {
        auto got;
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
        NullRestSchemaValidator::setLogger(logger);
    }

    auto runInView(hash<RestSchemaViewInfo> view, code code) {
        got = view.logger;
        return NullRestSchemaValidator::runInView(view, code);
    }
}

#! an object of the code's class
object sub make_object(string name) {
    switch (name) {
        case "ws": return new ThiefWs();
        case "redis": return new ThiefRedis();
        case "validator": return new ThiefValidator();
    }
    throw "TEST-ERROR", sprintf("unknown object %y", name);
}

#! the server-sent event data provider of the code, with a client of its class; the code keeps it, so that it is
#! destroyed by the code (see release())
our *ServerSentEventClientDataProvider sse_provider;

ServerSentEventClientDataProvider sub make_sse_provider() {
    ThiefSse sse();
    return sse_provider = new ServerSentEventClientDataProvider(sse);
}

#! destroys the objects that the code keeps
sub release() {
    delete sse_provider;
}
