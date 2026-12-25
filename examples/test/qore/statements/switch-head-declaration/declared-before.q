# for switch-head-declaration.qtest: switch statements over variables declared before them; prints one line for each
# function with the values that it returns for 1, 2, 3 and 4
%modern

int sub get(int i) {
    return i;
}

string sub declared(int a) {
    int x = get(a);
    switch (x) {
        case 1: return "one " + x;
        case 2: return "two " + x;
        default: return "other " + x;
    }
}

string sub assigned(int a) {
    int x;
    switch (x = get(a)) {
        case 1: return "one " + x;
        case 2: return "two " + x;
        default: return "other " + x;
    }
}

string sub fallThrough(int a) {
    int x = a;
    string rv = "";
    switch (x) {
        case 1: rv += "1";
        case 2: rv += "2"; x += 10;
        case 3: rv += "3"; break;
        default: rv += "d";
    }
    return rv + " " + x;
}

string sub nested(int a) {
    int x = a;
    switch (x) {
        case 1:
        case 2: {
            int y = x * 2;
            switch (y) {
                case 2: return "inner two " + x + " " + y;
                default: x += y;
            }
            break;
        }
        default: x = -x;
    }
    return "end " + x;
}

string sub inLoop(int a) {
    string rv = "";
    for (int i = 0; i < a; ++i) {
        int x = i;
        switch (x) {
            case 0: continue;
            case 1: rv += "one "; break;
            default: rv += x + " ";
        }
        rv += ".";
    }
    return rv;
}

string sub captured(int a) {
    int x = a;
    code c;
    switch (x) {
        case 1: c = int sub () { return ++x; }; break;
        default: c = int sub () { return x += 10; };
    }
    c();
    return "captured " + c() + " " + x;
}

string sub ifHead(int a) {
    if (int x = a - 1) {
        return "if " + x;
    }
    return "zero";
}

sub main() {
    hash<string, code> functions = {
        "declared": \declared(),
        "assigned": \assigned(),
        "fallThrough": \fallThrough(),
        "nested": \nested(),
        "inLoop": \inLoop(),
        "captured": \captured(),
        "ifHead": \ifHead(),
    };
    foreach hash<auto> i in (functions.pairIterator()) {
        list<string> l = ();
        for (int a = 1; a < 5; ++a) {
            push l, i.value(a);
        }
        printf("%s: %s\n", i.key, foldl $1 + ", " + $2, l);
    }
}
main();
