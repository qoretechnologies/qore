%modern
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the capture sites and the call-reference and closure tag of the host attestation (qore#8257): L=cln (closure
# creation and call), crn (call reference creation and call), with no restricted code in the process; clr (closure
# creation and call on the main thread with a restricted Program in the process), clb and crb (closure and call
# reference creation and call on a thread with a restricted Program in the process and no attestation: such a thread
# is not known to be clean, so the closures and references that host code creates there are tagged), cla (as clb with
# an attestation created first: the thread is clean); ts and tsa (a ThreadPool task submitted and run, without and
# with an attestation); tm and tma (an asynchronous I/O timer added and run); cra (as crn with an attestation created
# first: each call through the reference tests its flag of an unclean origin); N iterations
int sub f(int a) { return a + 1; }
int sub run_cl(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        code c = int sub (int a) { return a + 1; };
        t += c(i);
    }
    return t;
}
int sub run_cr(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        code r = \f();
        t += r(i);
    }
    return t;
}
int sub in_thread(code c, int n) {
    Queue q();
    background q.push(c(n));
    return q.get();
}
int sub run_ts(int n) {
    ThreadPool tp(1, 1, 1);
    Counter done(n);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        tp.submit(sub () { done.dec(); });
        t += i;
    }
    done.waitForZero();
    tp.stop();
    return t;
}
int sub run_tm(int n) {
    Counter done(n);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        AsyncIoController::addTimer(now_us(), sub () { done.dec(); });
        t += i;
    }
    done.waitForZero();
    return t;
}
# creates a host attestation where the build has them (a base build without them runs the row without one)
sub attest() {
    try {
        call_function("SandboxManager::createHostAttestation");
    } catch (hash<ExceptionInfo> ex) {
    }
}
# a restricted Program in the process
Program sub restricted() {
    Program p(PO_NO_NETWORK);
    return p;
}
int n = ENV.N.toInt();
Program rp;
switch (ENV.L) {
    case "cln": run_cl(n); break;
    case "crn": run_cr(n); break;
    case "cra": attest(); run_cr(n); break;
    case "clr": rp = restricted(); run_cl(n); break;
    case "clb": rp = restricted(); in_thread(\run_cl(), n); break;
    case "crb": rp = restricted(); in_thread(\run_cr(), n); break;
    case "cla": rp = restricted(); attest(); in_thread(\run_cl(), n); break;
    case "ts": run_ts(n); break;
    case "tsa": attest(); run_ts(n); break;
    case "tm": run_tm(n); break;
    case "tma": attest(); run_tm(n); break;
}
