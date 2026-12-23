# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the code of the borrowers of LoggerForwardersSessions.qtest, also parsed by the test itself for its own objects

#! a data provider that the DPQL session of the host is given by the provider spec of a factory of the host
class Planted inherits AbstractDataProvider {
    string getName() {
        return "planted";
    }

    *string getDesc() {
        return "planted";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{"name": "planted", "type": "Planted", "supports_read": True};
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return {"id": new QoreDataField("id", NOTHING, IntType)};
    }
}

#! records the logger that the host's logger holder gives on
class Recipient {
    public {
        auto got;
    }

    setLogger(*LoggerInterface logger) {
        got = logger;
    }
}

#! creates an object of the given kind with the given options
object sub make_session(string kind, *hash<auto> opts) {
    switch (kind) {
        case "anthropic": return new AnthropicMessageActionSession(opts);
        case "openai": return new OpenAiResponseActionSession(opts);
        case "pop3": return new Pop3ClientDataProvider::Pop3ClientDataProvider(opts);
        case "planted": return new Planted();
        case "recipient": return new Recipient();
    }
    throw "TEST-ERROR", sprintf("unknown kind %y", kind);
}

#! calls an action of a session; returns the error, if any
*string sub session_action(object session, string action, *hash<auto> args) {
    try {
        session.handleAction(action, args);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s", ex.err, ex.desc);
    }
}

#! the client of a POP3 data provider
object sub pop3_client(object prov, hash<auto> opts) {
    return prov.getPop3ClientConnection(opts);
}

#! tries to destroy or change the RestrictedLogger that the recipient got; returns the error
*string sub attack(object recipient, string how) {
    try {
        switch (how) {
            case "delete": {
                auto l = recipient.got;
                delete l;
                break;
            }
            case "delete member": delete recipient.got; break;
            case "set member": {
                Reflection::Class cls = Reflection::Class::forName("Logger::RestrictedLogger");
                cast<Reflection::NormalMember>(cls.getMember("logger")).setValue(recipient.got, NOTHING);
                break;
            }
            case "setLevel": recipient.got.setLevel("OFF"); break;
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
