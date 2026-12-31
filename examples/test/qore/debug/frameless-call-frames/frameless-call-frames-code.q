# The code whose frames frameless-call-frames.q looks up: part of that script, and parsed in child Programs.
# Each function that has the variable "mark" passes it by reference, so that every execution mode keeps it on the stack
# of local variables; the others do not, and can be called without a frame of their own.  Each returns its mark after
# the call, which shows the call whose variable was set.

# called by default values of parameters
our code glook;

sub set_look(code look) {
    glook = look;
}

sub keep(reference<string> r) {
}

string sub plain3(code look) {
    string mark = "plain3";
    keep(\mark);
    string rv = look();
    return rv + " " + mark;
}

string sub plain2(code look) {
    int i = 1;
    string rv = plain3(look);
    return i ? rv : "";
}

string sub plain1(code look) {
    string mark = "plain1";
    keep(\mark);
    string rv = plain2(look);
    return rv + " " + mark;
}

string sub leaf(code look, int n) {
    int i = n + 1;
    string rv = look();
    return i ? rv : "";
}

string sub nested1(code look) {
    string mark = "nested1";
    keep(\mark);
    string rv = leaf(look, 1);
    return rv + " " + mark;
}

string sub nested2(code look) {
    string mark = "nested2";
    keep(\mark);
    string rv = nested1(look);
    return rv + " " + mark;
}

string sub recurse(code look, int n) {
    int v = n * 2;
    if (!n) {
        return look();
    }
    string rv = recurse(look, n - 1);
    return v ? rv : "";
}

string sub recursion(code look) {
    string mark = "recursion";
    keep(\mark);
    string rv = recurse(look, 3);
    return rv + " " + mark;
}

class FramelessCalls {
    string leaf(code look, int n) {
        int i = n + 1;
        string rv = look();
        return i ? rv : "";
    }

    static string sleaf(code look, int n) {
        int i = n + 1;
        string rv = look();
        return i ? rv : "";
    }

    string marked(code look) {
        string mark = "marked";
        keep(\mark);
        string rv = leaf(look, 1);
        return rv + " " + mark;
    }

    # deep enough that the calls take the fast path of a call of a method
    string down(code look, int n) {
        int v = n * 2;
        if (!n) {
            return look();
        }
        string rv = down(look, n - 1);
        return v ? rv : "";
    }
}

string sub method(code look) {
    string mark = "method";
    keep(\mark);
    FramelessCalls c();
    string rv = c.leaf(look, 1);
    return rv + " " + mark;
}

string sub methods(code look) {
    string mark = "methods";
    keep(\mark);
    FramelessCalls c();
    string rv = c.marked(look);
    return rv + " " + mark;
}

string sub methodRecursion(code look) {
    string mark = "methodRecursion";
    keep(\mark);
    FramelessCalls c();
    string rv = c.down(look, 3);
    return rv + " " + mark;
}

string sub staticMethod(code look) {
    string mark = "staticMethod";
    keep(\mark);
    string rv = FramelessCalls::sleaf(look, 1);
    return rv + " " + mark;
}

string sub closure(code look) {
    string mark = "closure";
    keep(\mark);
    code f = string sub (int n) {
        int i = n + 1;
        string rv = look();
        return i ? rv : "";
    };
    string rv = f(1);
    return rv + " " + mark;
}

string sub builtinCall(code look) {
    string mark = "builtinCall";
    keep(\mark);
    string rv = call_function(\leaf(), look, 1);
    return rv + " " + mark;
}

string sub withDefault(int n, string s = glook()) {
    int i = n + 1;
    return i ? s : "";
}

string sub defaultValue(code look) {
    string mark = "defaultValue";
    keep(\mark);
    string rv = withDefault(1);
    return rv + " " + mark;
}

string sub closureDefault(code look) {
    string mark = "closureDefault";
    keep(\mark);
    code f = string sub (int n, string s = glook()) {
        return n ? s : "";
    };
    string rv = f(1);
    return rv + " " + mark;
}

string sub run_case(string name, code look) {
    set_look(look);
    switch (name) {
        case "plain": return plain1(look);
        case "nested": return nested2(look);
        case "recursion": return recursion(look);
        case "method": return method(look);
        case "methods": return methods(look);
        case "methodRecursion": return methodRecursion(look);
        case "staticMethod": return staticMethod(look);
        case "closure": return closure(look);
        case "builtinCall": return builtinCall(look);
        case "defaultValue": return defaultValue(look);
        case "closureDefault": return closureDefault(look);
    }
    throw "UNKNOWN-CASE", name;
}
