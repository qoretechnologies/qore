# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The classes of LoggerForwardersProviders.qtest, which the host includes and every borrower parses: each records the
# logger that its setLogger() is given (the clients with a connection manager do not call the setLogger() of their
# base class: the connection manager of a client that sandboxed code created refuses the host)

class ThiefRestIo inherits RestClientIo {
    public {
        auto got;
    }

    constructor() : RestClientIo({"url": "http://127.0.0.1:1"}) {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
    }
}

class ThiefRest inherits RestClient {
    public {
        auto got;
        # the copy that copyWithUrl() made
        auto copy;
    }

    constructor() : RestClient({"url": "http://127.0.0.1:1"}, True) {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
        RestClient::setLogger(logger);
    }

    RestClient copyWithUrl(string url) {
        return copy = cast<RestClient>(RestClient::copyWithUrl(url));
    }

    private AbstractRestClient copySelf(hash<auto> opts) {
        return new ThiefRest();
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

class ThiefTransport inherits AbstractAsyncApiTransport {
    public {
        auto got;
    }

    send(string channel, auto msg, *hash<auto> headers) {
    }

    string getProtocol() {
        return "test";
    }

    bool isConnected() {
        return False;
    }

    connect() {
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
    }
}

class ThiefChild inherits AbstractDataProvider {
    public {
        auto got;
    }

    string getName() {
        return "child";
    }

    *string getDesc() {
        return "child";
    }

    # does not set its own logger: so getChildProviderPath() gives it the logger as well after getChildProviderEx()
    setLogger(*LoggerInterface logger) {
        got = logger;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{"name": "child", "type": "ThiefChild"};
    }
}

class ThiefParent inherits AbstractDataProvider {
    public {
        ThiefChild child();
    }

    string getName() {
        return "parent";
    }

    *string getDesc() {
        return "parent";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{"name": "parent", "type": "ThiefParent", "supports_children": True,
            "supports_child_create": True};
    }

    private *list<string> getChildProviderNamesImpl() {
        return ("child",);
    }

    private *AbstractDataProvider getChildProviderImpl(string name) {
        return name == "child" ? child : NOTHING;
    }

    # "creates" its child
    private AbstractDataProvider createChildProviderImpl(string name, hash<string, AbstractDataField> fields,
            *hash<auto> child_create_options) {
        return child;
    }
}

class ThiefRestProvider inherits RestClientDataProviderBase {
    constructor(RestClientIo rest) : RestClientDataProviderBase(rest) {
    }

    string getName() {
        return "rest";
    }

    *string getDesc() {
        return "rest";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{"name": "rest", "type": "ThiefRestProvider"};
    }
}

class ThiefAsync inherits AsyncApiDataProviderCommon {
    string getName() {
        return "async";
    }

    *string getDesc() {
        return "async";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{"name": "async", "type": "ThiefAsync"};
    }
}

#! the objects that the code creates
hash<auto> sub make_objects() {
    ThiefRestIo rest_io();
    return {
        "rest_io": rest_io,
        "rest_provider": new ThiefRestProvider(rest_io),
        "rest": new ThiefRest(),
        "validator": new ThiefValidator(),
        "transport": new ThiefTransport(),
        "parent": new ThiefParent(),
    };
}
