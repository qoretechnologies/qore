#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of set-exception-chain.qtest (qore#8755): each case prints lines that must be the same in every execution
# mode and in a qcc-compiled executable

%modern

#! raises a chain of n + 1 exceptions: E0 -> E1 -> ... -> En, each with a secret in its description
sub raise_chain(int n) {
    if (!n) {
        throw "E0", "e0 secret";
    }
    # raised while the exception of the call below unwinds: chained to it
    on_exit throw "E" + n, sprintf("e%d secret", n);
    raise_chain(n - 1);
}

#! returns the exception with "secret" masked in it and in each exception chained to it
hash<ExceptionInfo> sub mask(hash<ExceptionInfo> ex) {
    ex.desc = replace(ex.desc, "secret", "<masked>");
    if (ex.next) {
        ex.next = mask(ex.next);
    }
    return ex;
}

#! returns "err: desc" of each exception of the chain
string sub chain(hash<ExceptionInfo> ex) {
    list<string> l = ();
    *hash<ExceptionInfo> h = ex;
    while (h) {
        push l, sprintf("%s: %s", h.err ?? "<none>", h.desc ?? "<none>");
        h = h.next;
    }
    return l.join(" -> ");
}

#! returns the number of exceptions of the chain
int sub chain_size(hash<ExceptionInfo> ex) {
    int n = 0;
    *hash<ExceptionInfo> h = ex;
    while (h) {
        ++n;
        h = h.next;
    }
    return n;
}

#! returns a chain of n exceptions N1 -> ... -> Nn made as hashes
hash<ExceptionInfo> sub make_chain(int n) {
    *hash<ExceptionInfo> c;
    for (int i = n; i > 0; --i) {
        hash<ExceptionInfo> h = <ExceptionInfo>{"err": "N" + i, "desc": "node"};
        if (c) {
            h.next = c;
        }
        c = h;
    }
    return c;
}

#! runs code that raises; prints the chain of the exception that leaves it
sub run(string label, code c) {
    try {
        c();
        printf("%s: no exception\n", label);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", label, chain(ex));
    }
}

#! calls set_exception_chain() for the code that called it (the exception of the thread)
sub helper(*hash<ExceptionInfo> next) {
    set_exception_chain(next);
}

#! an on_error handler masks the chain and rethrows a masked exception
sub on_error_rethrow() {
    on_error {
        hash<ExceptionInfo> m = mask($1);
        set_exception_chain(m.next);
        rethrow m.err, m.desc;
    }
    raise_chain(2);
}

#! an on_error handler masks the chain without rethrowing; an on_exit handler that runs after it raises another
#! exception, which follows the new chain
sub on_error_no_rethrow() {
    on_exit throw "LATER", "later";
    on_error {
        int before = active_exception_count();
        set_exception_chain(mask($1).next);
        printf("  on_error count change: %d\n", active_exception_count() - before);
    }
    raise_chain(2);
}

#! an on_error handler removes the chain; an on_exit handler that runs after it raises another exception
sub on_error_drop() {
    on_exit throw "LATER", "later";
    on_error {
        int before = active_exception_count();
        set_exception_chain();
        printf("  on_error drop count change: %d\n", active_exception_count() - before);
    }
    raise_chain(3);
}

#! an on_error handler sets a longer chain; an on_exit handler that runs after it raises another exception
sub on_error_grow() {
    on_exit throw "LATER", "later";
    on_error {
        int before = active_exception_count();
        set_exception_chain(make_chain(3));
        printf("  on_error grow count change: %d\n", active_exception_count() - before);
    }
    raise_chain(1);
}

#! an on_error handler with a catch block in it: the catch block's change applies to the exception that it handles,
#! and the on_error handler's change after the catch block ended applies to the exception of the on_error handler
sub on_error_catch() {
    on_error {
        try {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex) {
                set_exception_chain(<ExceptionInfo>{"err": "IC", "desc": "inner catch"});
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("  on_error inner catch: %s\n", chain(ex));
        }
        set_exception_chain(<ExceptionInfo>{"err": "OE", "desc": "outer on_error"});
    }
    raise_chain(2);
}

#! raises an exception whose chain an on_error handler sets
sub throw_with_on_error() {
    on_error set_exception_chain(<ExceptionInfo>{"err": "IE", "desc": "inner on_error"});
    throw "IN", "inner";
}

#! rethrows after an on_exit handler of the catch block that raises
sub catch_on_exit() {
    try {
        raise_chain(1);
    } catch (hash<ExceptionInfo> ex) {
        on_exit throw "CATCH-EXIT", "catch exit";
        set_exception_chain(mask(ex).next);
        rethrow;
    }
}

#! checks a call that must fail, in a catch block whose exception is then rethrown unchanged
sub negative(string label, code c) {
    try {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            try {
                c();
                printf("%s: no error\n", label);
            } catch (hash<ExceptionInfo> err) {
                printf("%s: %s\n", label, err.err);
            }
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: unchanged: %s\n", label, chain(ex));
    }
}

sub main() {
    # 2 and 3 masked chained exceptions, rethrown with new values
    foreach int n in (2, 3) {
        run(sprintf("replace %d", n), sub () {
            try {
                raise_chain(n);
            } catch (hash<ExceptionInfo> ex) {
                hash<ExceptionInfo> m = mask(ex);
                set_exception_chain(m.next);
                rethrow m.err, m.desc;
            }
        });
    }

    # the chain removed
    run("drop", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain();
            rethrow;
        }
    });

    # plain rethrow after the chain is replaced: the exception itself is unchanged
    run("plain rethrow", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain(mask(ex).next);
            rethrow;
        }
    });

    # rethrow with new values after the chain is replaced
    run("rethrow err desc", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain(mask(ex).next);
            rethrow "MASKED", "masked";
        }
    });

    # the ExceptionInfo hash of the catch block is not changed
    run("catch hash", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain();
            printf("  catch hash: %s\n", chain(ex));
            rethrow;
        }
    });

    # on_error handlers
    run("on_error rethrow", \on_error_rethrow());
    run("on_error no rethrow", \on_error_no_rethrow());
    run("on_error drop", \on_error_drop());
    run("on_error grow", \on_error_grow());

    # the call stacks and the locations of the exceptions given are kept, without a rethrow entry
    {
        list<auto> cs1;
        list<auto> cs2;
        hash<auto> loc1;
        try {
            try {
                raise_chain(2);
            } catch (hash<ExceptionInfo> ex) {
                cs1 = ex.next.callstack;
                cs2 = ex.next.next.callstack;
                loc1 = ex.next{"file", "line", "endline", "source", "offset", "lang", "type"};
                set_exception_chain(mask(ex).next);
                rethrow "MASKED", "masked";
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("callstacks kept: %y %y\n", ex.next.callstack == cs1, ex.next.next.callstack == cs2);
            printf("location kept: %y\n", ex.next{"file", "line", "endline", "source", "offset", "lang", "type"}
                == loc1);
            printf("callstack sizes: %y %y\n", ex.next.callstack.size() == cs1.size(), cs1.size() > 0);
            printf("rethrow entries: head %d, chained %d\n", (select ex.callstack, $1.type == "rethrow").size(),
                (select ex.next.callstack + ex.next.next.callstack, $1.type == "rethrow").size());
            printf("outer sees: %s / %s\n", ex.next.err, ex.next.next.err);
        }
    }

    # the depth cap: 20 chained exceptions are accepted, 21 are not and leave the chain unchanged
    foreach int n in (20, 21) {
        try {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex) {
                try {
                    set_exception_chain(make_chain(n));
                } catch (hash<ExceptionInfo> err) {
                    printf("cap %d: %s\n", n, err.err);
                }
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("cap %d: size %d, first chained %s\n", n, chain_size(ex), ex.next.err);
        }
    }

    # an exception without err (thrown with an unset value) is accepted
    run("no err", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            auto unset;
            try {
                throw unset, "no err desc";
            } catch (hash<ExceptionInfo> e2) {
                ex.next = e2;
            }
            set_exception_chain(ex.next);
            rethrow;
        }
    });

    # untyped hashes (as a function that rewrites any value returns them)
    run("untyped", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            hash<auto> h = {"err": "U1", "desc": "untyped", "callstack": (map {} + $1, ex.callstack),
                "next": {"err": "U2", "desc": "untyped 2", "type": "System"}};
            set_exception_chain(h);
            rethrow;
        }
    });

    # the call stack entries given as untyped hashes are CallStackInfo hashes in the chain, which typed code reads
    try {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            hash<auto> h = {"err": "U1", "desc": "untyped", "callstack": (map {} + $1, ex.callstack),
                "next": {"err": "U2", "desc": "untyped 2", "callstack": (map {} + $1, ex.next.callstack)}};
            set_exception_chain(h);
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        hash<CallStackInfo> c1 = ex.next.callstack[0];
        hash<CallStackInfo> c2 = ex.next.next.callstack[0];
        printf("typed callstacks: %s %s %s %y %y\n", ex.next.callstack.fullType(), c1.fullType(),
            c2.fullType(), c1.function == "raise_chain", c2.line > 0);
    }

    # an entry of a call stack is checked as a CallStackInfo hash: the error gives the error of the check
    foreach hash<auto> i in ({
        "callstack member type": {"line": "one"},
        "callstack unknown member": {"function": "f", "x": 1},
    }.pairIterator()) {
        try {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex) {
                set_exception_chain({"err": "C1", "desc": "d", "callstack": (i.value,)});
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            *list<*string> m = ex.desc
                =~ x/^set_exception_chain\(\): next\.callstack\[0\] is not a CallStackInfo hash: ([A-Z-]+):/;
            printf("%s: %s %s, chained %d\n", i.key, ex.err, m[0] ?? ex.desc, chain_size(ex) - 1);
        }
    }

    # the chain can only be changed by the code of the Program whose block handles the exception
    {
        Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_NO_TOP_LEVEL_STATEMENTS);
        p.parse("
sub drop() {
    set_exception_chain();
}

string sub own() {
    try {
        throw \"P1\", \"p1\";
    } catch (hash<ExceptionInfo> ex) {
        set_exception_chain(<ExceptionInfo>{\"err\": \"PN\", \"desc\": \"own\"});
        try {
            rethrow;
        } catch (hash<ExceptionInfo> ex2) {
            return ex2.next.err;
        }
    }
}

sub handled_and_continued() {
    on_error printf(\"  child on_error: %s\\n\", $1.err);
    throw \"P2\", \"p2\";
}
", "child");
        try {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex) {
                try {
                    p.callFunction("drop");
                    printf("child Program: no error\n");
                } catch (hash<ExceptionInfo> err) {
                    printf("child Program: %s\n", err.err);
                }
                # code of another Program that handles an exception of its own changes that one; the exception of
                # this block is then the one this code changes
                printf("child Program own: %s\n", p.callFunction("own"));
                set_exception_chain(<ExceptionInfo>{"err": "HN", "desc": "host"});
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("child Program: host chain %s\n", chain(ex));
        }
        # an exception that an on_error handler of another Program handled is handled by this block now
        try {
            try {
                p.callFunction("handled_and_continued");
            } catch (hash<ExceptionInfo> ex) {
                set_exception_chain(<ExceptionInfo>{"err": "CN", "desc": "continued"});
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("continued: %s\n", chain(ex));
        }
    }

    # the type of each exception of the chain: "System" for one of the runtime, "User" for any other value or none
    try {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain({"err": "T1", "desc": "t1", "type": "System", "next": {"err": "T2", "type": "User",
                "next": {"err": "T3", "type": "<masked>", "next": {"err": "T4"}}}});
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        list<string> types = ();
        *hash<ExceptionInfo> h = ex.next;
        while (h) {
            push types, sprintf("%s=%s", h.err, h.type);
            h = h.next;
        }
        printf("types: %s\n", types.join(" "));
    }

    # every string of the hash can be rewritten (as a masking function that rewrites every string does)
    try {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            hash<ExceptionInfo> m = ex.next;
            m.type = "<masked>";
            m.lang = "<masked>";
            m.file = "<masked>";
            list<hash<CallStackInfo>> cs = ();
            foreach hash<CallStackInfo> c in (m.callstack) {
                c.function = "<masked>";
                c.type = "<masked>";
                push cs, c;
            }
            m.callstack = cs;
            set_exception_chain(m);
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("masked strings: %s %s %s %y\n", ex.next.type, ex.next.lang, ex.next.file,
            (select ex.next.callstack, $1.function == "<masked>").size() == ex.next.callstack.size());
    }

    # negative cases: each leaves the chain unchanged
    try {
        set_exception_chain();
        printf("outside: no error\n");
    } catch (hash<ExceptionInfo> err) {
        printf("outside: %s\n", err.err);
    }
    try {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
        }
        set_exception_chain();
        printf("after catch: no error\n");
    } catch (hash<ExceptionInfo> err) {
        printf("after catch: %s\n", err.err);
    }
    negative("bad type", sub () { set_exception_chain({"err": "X", "type": 1}); });
    negative("bad callstack element", sub () { set_exception_chain({"err": "X", "callstack": (1,)}); });
    negative("bad callstack", sub () { set_exception_chain({"err": "X", "callstack": "str"}); });
    negative("bad file", sub () { set_exception_chain({"err": "X", "file": 1}); });
    negative("bad line", sub () { set_exception_chain({"err": "X", "line": "1"}); });
    negative("line out of range", sub () { set_exception_chain({"err": "X", "line": 1 << 40}); });
    negative("offset out of range", sub () { set_exception_chain({"err": "X", "offset": -(1 << 40)}); });
    # an exception of the runtime always has an error code and a description
    negative("System without desc", sub () { set_exception_chain({"err": "X", "type": "System"}); });
    negative("System with empty err", sub () { set_exception_chain({"err": "", "desc": "d", "type": "System"}); });
    negative("System with err not a string", sub () {
        set_exception_chain({"err": 1, "desc": "d", "type": "System"});
    });
    negative("bad next", sub () { set_exception_chain({"err": "X", "next": "str"}); });
    negative("bad second node", sub () { set_exception_chain({"err": "X", "next": {"err": "Y", "type": 1}}); });
    negative("not a hash", sub () {
        auto v = 1;
        set_exception_chain(v);
    });

    # an inner catch block's rewrite leaves the exception of the outer one unchanged
    run("nested", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex2) {
                set_exception_chain();
            }
            rethrow;
        }
    });

    # a rewrite in the outer catch block after an inner one ended applies to the outer one
    run("nested outer", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            try {
                raise_chain(1);
            } catch (hash<ExceptionInfo> ex2) {
            }
            set_exception_chain();
            rethrow;
        }
    });

    # a catch block in an on_error handler (qore#8755)
    run("on_error catch", sub () {
        on_error_catch();
    });

    # an on_error handler in code called by a catch block; the catch block's change after the call applies to its
    # own exception (qore#8755)
    run("catch on_error", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            try {
                throw_with_on_error();
            } catch (hash<ExceptionInfo> ex2) {
                printf("  catch inner on_error: %s\n", chain(ex2));
            }
            set_exception_chain(<ExceptionInfo>{"err": "OC", "desc": "outer catch"});
            rethrow;
        }
    });

    # a new exception does not take the chain
    run("throw", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            set_exception_chain(mask(ex).next);
            throw "NEW", "new";
        }
    });

    # an on_exit handler of the catch block raises after the rethrow
    run("catch on_exit", \catch_on_exit());

    # a function called by the catch block changes the exception of the thread
    run("helper", sub () {
        try {
            raise_chain(2);
        } catch (hash<ExceptionInfo> ex) {
            helper(mask(ex).next);
            rethrow;
        }
    });

    # a background thread started by a catch block has no exception being handled; its own catch block has
    run("thread", sub () {
        try {
            raise_chain(1);
        } catch (hash<ExceptionInfo> ex) {
            Queue q();
            background sub () {
                try {
                    set_exception_chain();
                    q.push("no error");
                } catch (hash<ExceptionInfo> err) {
                    q.push(err.err);
                }
                try {
                    try {
                        raise_chain(2);
                    } catch (hash<ExceptionInfo> ex2) {
                        set_exception_chain(mask(ex2).next);
                        rethrow;
                    }
                } catch (hash<ExceptionInfo> ex2) {
                    q.push(chain(ex2));
                }
            }();
            printf("  thread: %s\n", q.get());
            printf("  thread catch: %s\n", q.get());
            rethrow;
        }
    });

    printf("active exceptions: %d\n", active_exception_count());
}

main();
