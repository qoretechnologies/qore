# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the cases of observer-thread-end.qtest; the arguments are the case and the class of the datasources

%modern

#! the datasources; the mutation observer of each one writes to the other when a transaction has ended
our hash<string, object> ds;

*hash<SqlMutationDecisionInfo> sub observe(hash<SqlMutationEventInfo> ev) {
    if (ev.event != SQL_MUTATION_EVENT_OUTCOME) {
        return;
    }
    try {
        # starts a transaction, which the end of the thread rolls back, which calls the observer again
        ds{ev.arg}.exec("insert into log values (1)");
    } catch (hash<ExceptionInfo> ex) {
        stderr.printf("+refused %s\n", ex.err);
    }
}

#! thread-local data that uses the connection that the thread holds when it is destroyed
class HeldUser {
    destructor() {
        ds.a.exec("insert into log values (1)");
        ds.a.commit();
        stderr.printf("+held\n");
    }
}

#! a thread resource handler that starts a transaction and sets itself again
sub renew(SQLStatement stmt) {
    try {
        ds.a.exec("insert into t values (1)");
    } catch (hash<ExceptionInfo> ex) {
        stderr.printf("+refused %s\n", ex.err);
        # a statement can be closed without the connection
        stmt.close();
        stderr.printf("+closed\n");
        return;
    }
    if (!get_thread_data("k")) {
        save_thread_data("k", new HeldUser());
    }
    set_thread_resource(\renew(), stmt);
}

#! thread-local data that sets the handler when it is destroyed
class Renewer {
    private {
        SQLStatement stmt;
    }

    constructor(SQLStatement stmt) {
        self.stmt = stmt;
    }

    destructor() {
        set_thread_resource(\renew(), stmt);
    }
}

SQLStatement sub get_statement() {
    ds.a = create_object(ARGV[1], "dbitest:user/pass@a");
    SQLStatement stmt(ds.a);
    stmt.prepare("select 1");
    ds.a.rollback();
    return stmt;
}

sub held() {
    SQLStatement stmt = get_statement();
    background sub () { set_thread_resource(\renew(), stmt); }();
}

sub held_by_data() {
    SQLStatement stmt = get_statement();
    background sub () { save_thread_data("renewer", new Renewer(stmt)); }();
}

sub observers() {
    foreach string name in ("a", "b") {
        ds{name} = create_object(ARGV[1], "dbitest:user/pass@" + name);
    }
    ds.a.setMutationObserver(\observe(), SQL_MUTATION_MASK_TX, "b");
    ds.b.setMutationObserver(\observe(), SQL_MUTATION_MASK_TX, "a");
    # the thread ends with a transaction in progress
    background sub () { ds.a.exec("insert into t values (1)"); }();
}

call_function(ARGV[0]);
printf("end\n");
