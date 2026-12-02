#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%requires ImmAsk

const Timeout = 30s;

# Both observations are made in the callback. ImmAsk returns the immediate caller of library code.
hash<auto> sub observe() {
    auto caller = ImmAsk::ask();
    return {"restricted": SandboxManager::isCallerRestricted(DOM_NETWORK), "library_restricted": caller.restricted,
        "program_id": caller.program_id};
}

sub checkHost(hash<auto> seen, int host) {
    if (seen.restricted !== False || seen.library_restricted !== False || seen.program_id != host) {
        throw "HOST-CALLBACK-ERROR", sprintf("unexpected host caller: %y", seen);
    }
}

sub signalCase(int host) {
    Queue done();
    set_signal_handler(SIGUSR1, sub (int sig) { done.push({"sig": sig, "seen": observe()}); });
    on_exit remove_signal_handler(SIGUSR1);
    kill(getpid(), SIGUSR1);
    auto event = done.get(Timeout);
    if (event.sig != SIGUSR1) {
        throw "HOST-CALLBACK-ERROR", "expected SIGUSR1";
    }
    checkHost(event.seen, host);
}

sub pollCase(int host) {
    Socket listener();
    on_exit listener.close();
    listener.bindINET("127.0.0.1", 0, True, AF_INET);
    listener.listen();
    Socket client();
    on_exit client.close();
    client.connect("127.0.0.1:" + listener.getSocketInfo().port, Timeout);
    Socket peer = listener.accept(Timeout);
    on_exit peer.close();
    peer.send("x");
    PollPipeline read(client);
    read.addRecvExact(1);
    Queue done();
    DelegatingPollOperation op(read, sub (hash<SocketPollResultInfo> r) {
        done.push({"ex": r.ex, "canceled": r.canceled, "data": r.spop.getOutput(), "seen": observe()});
    });
    string owner = sprintf("host-callback-origin-%d", getpid());
    on_exit AsyncIoController::cancelByOwner(owner);
    AsyncIoController::submit(<SocketPollOperationInfo>{"sock": client, "spop": op, "owner": owner, "to": Timeout});
    auto event = done.get(Timeout);
    if (event.ex || event.canceled || event.data !== <78>) {
        throw "HOST-CALLBACK-ERROR", sprintf("read failed: %y", event);
    }
    checkHost(event.seen, host);
}

# Install a synthetic caller record on the host test thread. The empty Program supplies the record's identity.
# Only the host's own observer runs, and the same observer checks restoration after the record goes out of scope.
sub syntheticCase(int host) {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        throw "HOST-CALLBACK-ERROR", "the synthetic record requires a debug build";
    }
    Program origin(PO_NEW_STYLE);
    origin.setSandboxManager(new SandboxManager());
    code on_thread = hash<auto> sub () {
        Queue done();
        background done.push(observe());
        return done.get(Timeout);
    };
    hash<auto> seen = call_function("dbg_call_with_sandboxed_caller_record", origin, on_thread);
    if (seen.program_id != host || seen.library_restricted !== True) {
        throw "HOST-CALLBACK-ERROR", sprintf("thread did not inherit the synthetic origin: %y", seen);
    }
    checkHost(on_thread(), host);
}

int host = SandboxManager::getCallerProgramId();
switch (ARGV[0]) {
    case "signal":
        signalCase(host);
        break;
    case "poll":
        pollCase(host);
        break;
    case "synthetic":
        syntheticCase(host);
        break;
    default:
        throw "HOST-CALLBACK-ERROR", sprintf("unknown case: %y", ARGV);
}
print("ok\n");
