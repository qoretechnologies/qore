# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of LentConnectionClients.qtest: sandboxed code makes an event provider with the connection of a given name
# and sets a callback of its client, in a process whose QORE_CONNECTION_PROVIDERS names the test provider
# arguments: <exec mode> <uncontrolled APIs: 0|1> <kind: a2a|mcp> <connection name>; prints the result

%modern
%no-child-restrictions
%requires A2aClientDataProvider
%requires McpClientDataProvider

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

# the code of the borrower
const TenantCode = '
%modern
%requires DataProvider
%requires A2aClientDataProvider
%requires McpClientDataProvider

object sub make_a2a(string name) {
    return new A2aClientDataProvider::A2aEventDataProvider({"a2aconnection": name});
}

object sub make_mcp(string name) {
    return new McpClientDataProvider::McpNotificationEventDataProvider({"mcpconnection": name});
}

string sub set_callback(object client, string kind) {
    try {
        if (kind == "a2a") {
            client.setCallback("onTaskStatusUpdate", sub (string event, hash<auto> info) { });
        } else {
            client.setCallback("onToolsChanged", sub () { });
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "set";
}
';

string kind = ARGV[2];

Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.setExecMode(Modes{ARGV[0]});
p.parse(TenantCode, "code");
SandboxManager sm();
sm.setUncontrolledApiPolicy(ARGV[1] == "1");
sm.setIsolationDomain("tenant-a");
sm.setNetworkDefaultPolicy(True);
p.setSandboxManager(sm);

object provider = p.callFunction("make_" + kind, ARGV[3]);
object client = kind == "a2a" ? provider.getA2aClient() : provider.getMcpClient();
printf("%s\n", p.callFunction("set_callback", client, kind));
