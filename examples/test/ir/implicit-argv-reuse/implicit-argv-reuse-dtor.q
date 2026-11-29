%modern
# the destructors of ImplicitArgvReuseDtor (as an AOT module, its compiled destructor sets no argument context of its
# own) run operators while the implicit argument list that holds their object is released: by a map, select, map-select
# or streaming operator of this script, or by the argument list of a call; see implicit-argv-reuse.qtest (qore#5694)

%requires ImplicitArgvReuseDtor

sub call_args(DtorLog log, ...) {
    log.lines += sprintf("call %d", argv.size());
}

sub run_case(string name, code c) {
    DtorLog log();
    c(log);
    printf("%s: %s\n", name, log.lines.join("; "));
}

sub main() {
    for (int i = 0; i < 3; ++i) {
        run_case("map", sub (DtorLog log) {
            list r = map $1.n, new DtorIt(log, "m", 2);
            log.lines += sprintf("map %y", r);
        });
        run_case("map_ctx", sub (DtorLog log) {
            list r = map ($2 ?? $1.n), new DtorIt(log, "c", 2);
            log.lines += sprintf("map_ctx %y", r);
        });
        run_case("depth2", sub (DtorLog log) {
            list r = map ($2 ?? $1.n), new DtorIt(log, "d", 1, 2);
            log.lines += sprintf("depth2 %y", r);
        });
        run_case("select", sub (DtorLog log) {
            list r = select new DtorIt(log, "s", 3), ($2 ?? $1.n != "s2");
            log.lines += sprintf("select %d", r.size());
        });
        run_case("map_select", sub (DtorLog log) {
            list r = map ($2 ?? $1.n), new DtorIt(log, "ms", 2), ($2 ?? True);
            log.lines += sprintf("map_select %y", r);
        });
        run_case("any", sub (DtorLog log) {
            log.lines += sprintf("any %y", (any ($2 ?? $1.n == "a2"), new DtorIt(log, "a", 3)));
        });
        run_case("call", sub (DtorLog log) {
            call_args(log, new DtorObj(log, "arg"));
        });
    }
}

main();
