#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (c) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the worker of ir-lowering-stack.qtest: runs the functions of a Program in the execution mode given, in threads with
# the stack sizes given (in KB), and prints the outcome of each step on stdout as "<KEY>: <outcome>", and "STATUS: done"
# at the end; the lowerings of the functions to IR (QORE_IR_OPT_STATS: "IR-OPT: <name>: ...") and the lowerings stopped
# for lack of stack (QORE_IR_TRACE_FALLBACK) are written on stderr, where the worker marks the steps with "MARK: <step>"
# lines
# usage: ir-lowering-stack-worker.q <ast|ir|jit|tiered> <case> [<args>...]
# cases:
#   small <KB>           calls small functions at the top level of a thread with the stack size given: total(), which
#                        g() calls as well, first
#   issue <depth> <KB>   the script of qore#8033: a recursion of the depth given calls f() in a thread with the stack
#                        size given, then the main thread calls f()
#   unwind <KB>          a recursion until the stack limit in a thread with the stack size given calls f() 20 times at
#                        the deepest level that catches the exception and once at each level as it returns
#   tiny <KB>            calls f() 20 times in a thread with the stack size given, then twice in the main thread
#   splitretry <KB>      calls f() once in the main thread, then runs the unwind case in a thread with the stack size
#                        given, then calls f() in the main thread again
#   deep <KB>            calls functions nested as deeply as the parser accepts in a thread with the stack size given,
#                        then in the main thread

%modern

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the functions of the Program: small functions, and a recursion that calls f() at each level as it returns
const Code = "%modern
int sub f(int x) { int y = x * 2; return y + 1; }
int sub g(int n) { hash<string, int> h; for (int i = 0; i < n; ++i) { h{i.toString()} = i * i; } return total(h.values()); }
int sub total(list<int> l) { int s = 0; foreach int v in (l) { s += v; } return s; }
int sub r(int n) { if (!n) { return f(1); } return r(n - 1) + 0; }
our bool bottom_done;
our *string bottom_err;
our int levels;
int sub unwind(int n) {
    int v;
    try {
        v = unwind(n + 1);
    } catch (hash<ExceptionInfo> ex) {
        # the deepest level that catches the exception calls f() repeatedly with the same stack
        if (!bottom_done) {
            bottom_done = True;
            bottom_err = ex.err;
            for (int i = 0; i < 20; ++i) {
                try {
                    v += f(i);
                } catch (hash<ExceptionInfo> ex1) {
                }
            }
        }
    }
    ++levels;
    return v + f(n);
}
";

#! functions nested as deeply as the parser accepts (up to 1000 nested syntax elements; a call and a block are two each)
const DeepCode = "
int sub id(int x) { return x; }
int sub deep_add() { int x = 1; return " + strmul("x + ", 900) + "x; }
string sub deep_concat() { string x = \"a\"; return (" + strmul("x + ", 900) + "x).size().toString(); }
int sub deep_call() { return " + strmul("id(", 450) + "1" + strmul(")", 450) + "; }
int sub deep_block() { int x = 0; " + strmul("{ ++x; ", 450) + strmul(" }", 450) + " return x; }
";

#! the functions of DeepCode
const DeepFunctions = ("deep_add", "deep_concat", "deep_call", "deep_block");

string mode_name = ARGV[0];
ExecMode mode = Modes{mode_name};
string case_name = ARGV[1];

# the functions are lowered when they are called, not when the Program is committed (as in the script of qore#8033)
Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
p.setExecMode(EM_AST);
p.parse(Code + DeepCode, "ir-lowering-stack");
p.setExecMode(mode);

#! marks a step on stderr, in the order of the lowerings that the library writes there
sub mark(string step) {
    stderr.printf("MARK: %s\n", step);
}

#! sets the stack size of new threads
sub set_stack(int kb) {
    set_default_thread_stack_size(kb * 1024);
}

#! runs the code in a thread and returns its outcome; the thread is joined
string sub in_thread(code c) {
    Queue q();
    int tid = background sub () {
        string rv;
        try {
            rv = "ok: " + c();
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err + ": " + ex.desc.split("\n")[0];
        }
        q.push(rv);
    }();
    thread_join(tid);
    return q.size() ? q.get() : "THREAD: ended without its outcome";
}

#! calls a function of the Program and returns its outcome
string sub call(string func, auto arg) {
    try {
        return "ok: " + p.callFunction(func, arg);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc.split("\n")[0];
    }
}

hash<string, string> h;
switch (case_name) {
    case "small": {
        set_stack(ARGV[2].toInt());
        mark("thread");
        h.THREAD = in_thread(string sub () {
            # total() first: each function is lowered at its first call, here at the top level of the thread
            return sprintf("%d %d %d %d %d", p.callFunction("total", (1, 2, 3)), p.callFunction("f", 1),
                p.callFunction("f", 2), p.callFunction("g", 3), p.callFunction("g", 4));
        });
        mark("end");
        break;
    }

    case "issue": {
        int depth = ARGV[2].toInt();
        set_stack(ARGV[3].toInt());
        mark("thread");
        h.THREAD = in_thread(string sub () { return sprintf("%d", p.callFunction("r", depth)); });
        mark("main");
        h.MAIN1 = call("f", 2);
        h.MAIN2 = call("f", 3);
        mark("end");
        break;
    }

    case "unwind": {
        set_stack(ARGV[2].toInt());
        mark("thread");
        h.THREAD = in_thread(string sub () {
            p.callFunction("unwind", 0);
            return sprintf("%y %d", p.getGlobalVariable("bottom_err"), p.getGlobalVariable("levels"));
        });
        mark("main");
        h.MAIN = call("f", 4);
        mark("end");
        break;
    }

    case "splitretry": {
        mark("main1");
        h.MAIN1 = call("f", 2);
        set_stack(ARGV[2].toInt());
        mark("thread");
        h.THREAD = in_thread(string sub () {
            p.callFunction("unwind", 0);
            return sprintf("%y %d", p.getGlobalVariable("bottom_err"), p.getGlobalVariable("levels"));
        });
        mark("main");
        h.MAIN = call("f", 4);
        mark("end");
        break;
    }

    case "tiny": {
        set_stack(ARGV[2].toInt());
        mark("thread");
        h.THREAD = in_thread(string sub () {
            int s;
            for (int i = 0; i < 20; ++i) {
                s += p.callFunction("f", i);
            }
            return sprintf("%d", s);
        });
        mark("main");
        h.MAIN1 = call("f", 2);
        h.MAIN2 = call("f", 3);
        mark("end");
        break;
    }

    case "deep": {
        set_stack(ARGV[2].toInt());
        mark("thread");
        foreach string func in (DeepFunctions) {
            h{"THREAD-" + func.upr()} = in_thread(string sub () { return p.callFunction(func).toString(); });
        }
        mark("main");
        foreach string func in (DeepFunctions) {
            h{"MAIN-" + func.upr()} = call(func, NOTHING);
        }
        mark("end");
        break;
    }

    default:
        throw "UNKNOWN-CASE", case_name;
}

map printf("%s: %s\n", $1.key, $1.value), h.pairIterator();
printf("STATUS: done\n");
