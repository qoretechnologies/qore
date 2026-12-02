%modern
# the branch of an if statement that a boolean constant condition does not take is not part of the compiled code of
# its function: its locals and the code that reaches locals through the runtime local stack cost the function nothing
# (qore#8129); see constant-branch-locals.qtest

const Dead = False;
const Live = True;

#! a branch that is never taken: its code reaches the locals through the runtime local stack
int sub dead_branch(int x) {
    int t = x + 1;
    if (Dead) {
        list<auto> l = (x, t, "s" + x);
        hash<auto> h = {"k": x, "l": l};
        call_function("no_such_function_8129", sprintf("%y", h), l.size());
    }
    return t * 2;
}

#! the same function without the branch
int sub no_branch(int x) {
    int t = x + 1;
    return t * 2;
}

#! the else branch of a false constant runs, with its own locals and a closure that captures one of them
int sub else_branch(int x) {
    int t = x + 1;
    if (Dead) {
        call_function("no_such_function_8129", t);
    } else {
        int u = t * 3;
        code c = int sub () { return u + x; };
        t = c();
    }
    return t;
}

#! the branch of a true constant runs, the else branch does not
string sub true_branch(int x) {
    string s = "v";
    if (Live) {
        list<int> l = (x, x + 1);
        s += sprintf("%y", l);
    } else {
        hash<auto> h = {"x": x};
        call_function("no_such_function_8129", h);
    }
    return s;
}

#! an else-if chain of constants and a condition evaluated at run time
string sub chain(int x) {
    if (Dead) {
        return "dead";
    } else if (x > 1) {
        return "big";
    } else if (Live) {
        string s = "small";
        if (Dead) {
            call_function("no_such_function_8129", s);
        }
        return s;
    }
    return "none";
}

class Holder {
    public {
        hash<auto> h = {"a": 1};
        int n = 2;
    }

    #! a method with a branch that is never taken, as in qore#8129's report
    int run(int x) {
        int t = x + n;
        if (Dead) {
            list<auto> l = (x, t, "s" + x);
            hash<auto> hh = {"k": x, "l": l};
            call_function("no_such_function_8129", sprintf("%y %y", hh, h), l.size());
        }
        return t + h.a;
    }

    int runNoBranch(int x) {
        int t = x + n;
        return t + h.a;
    }
}

Holder holder();
# each function three times: the compiled modes compile the functions on later calls
for (int i = 0; i < 3; ++i) {
    printf("dead_branch: %y no_branch: %y\n", dead_branch(i), no_branch(i));
    printf("else_branch: %y\n", else_branch(i));
    printf("true_branch: %y\n", true_branch(i));
    printf("chain: %y\n", chain(i));
    printf("run: %y runNoBranch: %y\n", holder.run(i), holder.runNoBranch(i));
}
