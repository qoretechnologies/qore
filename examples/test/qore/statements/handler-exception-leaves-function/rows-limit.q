#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Exits that run more handlers than the compiler lowers inline. Prints one line per call.

%modern
%disable-all-warnings

our string got;

sub out(string s) { got += s + " "; }
sub thr(int p) { if (p) { throw "T"; } }

int sub many(int p) {
    on_exit out("h0");
    on_exit out("h1");
    on_exit out("h2");
    on_exit out("h3");
    on_exit out("h4");
    on_exit out("h5");
    on_exit out("h6");
    on_exit out("h7");
    on_exit out("h8");
    on_exit out("h9");
    on_exit out("h10");
    on_exit out("h11");
    on_exit out("h12");
    on_exit out("h13");
    on_exit out("h14");
    on_exit out("h15");
    on_exit out("h16");
    on_exit out("h17");
    on_exit out("h18");
    on_exit out("h19");
    on_exit out("h20");
    on_exit out("h21");
    on_exit out("h22");
    on_exit out("h23");
    on_exit out("h24");
    on_exit out("h25");
    on_exit out("h26");
    on_exit out("h27");
    on_exit out("h28");
    on_exit out("h29");
    on_exit out("h30");
    on_exit out("h31");
    on_exit out("h32");
    on_exit out("h33");
    on_exit out("h34");
    on_exit out("h35");
    on_exit out("h36");
    on_exit out("h37");
    on_exit out("h38");
    on_exit out("h39");
    on_exit out("h40");
    on_exit out("h41");
    on_exit out("h42");
    on_exit out("h43");
    on_exit out("h44");
    on_exit out("h45");
    on_exit out("h46");
    on_exit out("h47");
    on_exit out("h48");
    on_exit out("h49");
    on_exit out("h50");
    on_exit out("h51");
    on_exit out("h52");
    on_exit out("h53");
    on_exit out("h54");
    on_exit out("h55");
    on_exit out("h56");
    on_exit out("h57");
    on_exit out("h58");
    on_exit out("h59");
    on_exit out("h60");
    on_exit out("h61");
    on_exit out("h62");
    on_exit out("h63");
    on_exit out("h64");
    on_exit out("h65");
    on_exit out("h66");
    on_exit out("h67");
    on_exit out("h68");
    on_exit out("h69");
    foreach int i in (1, 2) {
        on_exit out("loop" + i);
        {
            on_error out("err");
            on_exit thr(p == i ? 1 : 0);
            if (i == 2) {
                return 1;
            }
        }
    }
    return 2;
}

foreach int p in (0, 1, 2) {
    got = "";
    string e = "";
    auto v;
    try { v = many(p); } catch (hash<ExceptionInfo> ex) { e = "!" + ex.err; }
    printf("%d: %s%s %y\n", p, got, e, v);
}
