#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# A lock that a handler gives back is free when the function is left, whatever a handler registered after it raises.
# Prints one line per call.

%modern
%disable-all-warnings

our Mutex m();
sub thr(int x) { if (x) { throw "T"; } }
sub cleanup(int x) { thr(x); }
sub c1(int x) { m.lock(); on_exit m.unlock(); on_exit { cleanup(x); } }
sub c2(int x) { m.lock(); on_exit m.unlock(); on_exit { on_error printf("cleanup failed\n"); cleanup(x); } }
sub c3(int x) { m.lock(); on_exit m.unlock(); on_success { on_error printf("cleanup failed\n"); cleanup(x); } }
sub c4(int x) { m.lock(); on_exit m.unlock(); on_exit { { on_error printf("cleanup failed\n"); cleanup(x); } } }
sub c5(int x) { m.lock(); on_exit m.unlock(); on_exit { on_error printf("cleanup failed\n"); on_exit cleanup(x); } }
sub c6(int x) { m.lock(); on_exit m.unlock(); on_success { on_error printf("cleanup failed\n"); on_exit cleanup(x); } }
sub c7(int x) { m.lock(); on_exit m.unlock(); on_exit { on_success printf(""); on_exit cleanup(x); } }
sub c8(int x) { m.lock(); on_exit m.unlock(); on_exit { on_exit cleanup(x); } }
sub c9(int x) { m.lock(); on_exit m.unlock(); on_success { on_error { } on_exit { throw "T"; } } }
sub c10(int x) { m.lock(); on_exit m.unlock(); { on_error printf("inner failed\n"); on_exit cleanup(x); } }
sub c11(int x) { m.lock(); on_exit m.unlock(); { on_error { } on_exit { throw "T"; } } }
sub c12(int x) { m.lock(); on_exit m.unlock(); { on_exit cleanup(x); } }
sub c13(int x) { m.lock(); { on_exit m.unlock(); { on_error printf("inner failed\n"); on_exit cleanup(x); } } }
sub c14(int x) { m.lock(); on_exit m.unlock(); on_error printf("own\n"); on_exit cleanup(x); }
sub c15(int x) { m.lock(); on_exit m.unlock(); try { on_error printf("inner failed\n"); on_exit cleanup(x); } catch (hash<ExceptionInfo> ex) { printf("caught\n"); } }
int k = 0;
foreach code c in ((\c1(), \c2(), \c3(), \c4(), \c5(), \c6(), \c7(), \c8(), \c9(), \c10(), \c11(), \c12(), \c13(), \c14(), \c15())) {
    ++k;
    foreach int x in (0, 1) {
        string e = "no exception";
        try { c(x); } catch (hash<ExceptionInfo> ex) { e = ex.err + (ex.next ? "+" + ex.next.err : ""); }
        bool held = m.trylock() != 0;
        m.unlock();
        printf("c%d(%d): %s: lock %s\n", k, x, e, held ? "STILL HELD" : "free");
    }
}
