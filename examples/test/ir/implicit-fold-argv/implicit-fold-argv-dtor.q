%modern
# the destructors of ImplicitFoldArgvDtor (as an AOT module, its compiled destructor sets no argument context of its
# own) run folds while the implicit argument list that holds their object is released: by a fold, map or the
# arguments of a call of this script; see implicit-fold-argv.qtest (qore#5809)

%requires ImplicitFoldArgvDtor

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
        run_case("foldl", sub (DtorLog log) {
            auto r = foldl $2, new DtorIt(log, "f", 3);
            log.lines += sprintf("foldl %s", r.n);
        });
        run_case("foldl_ctx", sub (DtorLog log) {
            auto r = foldl ($3 ?? $2), new DtorIt(log, "c", 3);
            log.lines += sprintf("foldl_ctx %s", r.n);
        });
        run_case("depth2", sub (DtorLog log) {
            auto r = foldl ($3 ?? $2), new DtorIt(log, "d", 2, 2);
            log.lines += sprintf("depth2 %s", r.n);
        });
        run_case("map", sub (DtorLog log) {
            list r = map ($2 ?? $1.n), new DtorIt(log, "m", 2);
            log.lines += sprintf("map %y", r);
        });
        run_case("call", sub (DtorLog log) {
            call_args(log, new DtorObj(log, "arg"));
        });
    }
}

main();
