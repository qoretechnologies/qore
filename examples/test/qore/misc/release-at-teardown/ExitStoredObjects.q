%modern

# cases of ExitStoredObjects.qtest (qore#9830): the argument is the case
class T {
    private { string name; }
    constructor(string n) { name = n; }
    destructor() { printf("%s: %s\n", name, Text); }
}

const Text = "destructor runs";

class Reader inherits T {
    constructor(string n) : T(n) {}
    destructor() { printf("the registry has: %y\n", get_app_registry("exit-a-text")); }
}

#! Reads values without an object that are stored under names before its own
class LateReader {
    destructor() {
        printf("hash: %y, list: %y, option: %y, big: %y, object: %y\n", get_app_registry("exit-hash"),
            get_app_registry("exit-list"), get_module_option("exit-test", "paths"),
            get_app_registry("exit-big").size(), exists get_app_registry("exit-deep"));
    }
}

#! Returns a list of 100,000 values in a hash that is nested 200 deep
hash<auto> sub deep(auto last) {
    list<auto!> l = map $1, xrange(100000);
    l += last;
    hash<auto!> h = {"v": l};
    for (int i = 0; i < 200; ++i) {
        h = {"v": h, "n": i};
    }
    return h;
}

#! Reads a hash with a closure that is stored under a name before its own
class CodeReader {
    destructor() {
        printf("closure without an object: %y\n", exists get_app_registry("exit-a-code").c);
    }
}

class Again {
    private { int n; }
    constructor(int i) { n = i; }
    destructor() {
        if (n < 3) { printf("again: %d\n", n); }
        set_app_registry("exit-again", new Again(n + 1));
    }
}

class Thrower {
    destructor() { throw "EXIT-TEST-ERROR", "from the destructor"; }
}

switch (ARGV[0]) {
    case "registry": set_app_registry("exit-obj", new T("registry")); break;
    case "option": set_module_option("exit-test", "obj", new T("option")); break;
    case "nested": set_app_registry("exit-obj", {"l": (1, {"o": new T("nested")})}); break;
    case "closure": {
        T t("closure");
        # the closure alone holds the variable after the block
        set_app_registry("exit-obj", sub () { printf("%y\n", t); });
        break;
    }
    # the object is held only by a variable of a closure in a hash; a hash with a closure without an object stays
    case "nested-closure": {
        T t("nested closure");
        set_app_registry("exit-a-code", {"c": int sub () { return 1; }});
        set_app_registry("exit-obj", {"l": ({"c": sub () { printf("%y\n", t); }},)});
        set_app_registry("exit-reader", new CodeReader());
        break;
    }
    case "removed": {
        set_app_registry("exit-obj", new T("removed"));
        set_app_registry("exit-obj", NOTHING);
        break;
    }
    # a global variable's destructor reads the registry, which is released after the variables
    case "global": break;
    # the values that are no objects stay for the destructors of the others, whatever the order of the names is
    case "reader": {
        set_app_registry("exit-a-text", "text");
        set_app_registry("exit-obj", new Reader("reader"));
        break;
    }
    # a list or a hash without an object stays, whatever its size and depth is; one with an object is released
    case "late": {
        set_app_registry("exit-hash", {"path": "/x"});
        set_app_registry("exit-list", (1, 2));
        set_module_option("exit-test", "paths", {"a": ("/x", "/y")});
        set_app_registry("exit-big", deep("no object"));
        set_app_registry("exit-deep", deep(new T("deep")));
        set_app_registry("exit-reader", new LateReader());
        break;
    }
    case "both": {
        set_app_registry("exit-obj", new T("registry"));
        set_module_option("exit-test", "obj", new T("option"));
        break;
    }
    # a Program that ends before the process does releases nothing that is stored
    case "child": {
        set_app_registry("exit-obj", new T("registry"));
        Program p(PO_NEW_STYLE);
        p.parse("int sub f() { return 1; }", "child");
        p.callFunction("f");
        delete p;
        printf("after the child: %y\n", get_app_registry("exit-obj").className());
        break;
    }
    # a destructor that always stores a new object does not keep the process from ending; the last one is released
    # when its Program is gone
    case "again": set_app_registry("exit-again", new Again(0)); break;
    case "error": set_app_registry("exit-obj", new Thrower()); break;
}
if (ARGV[0] == "global") {
    set_app_registry("exit-a-text", new T("registry"));
    keep = new Holder();
}
printf("end of the script\n");

class Holder {
    destructor() { printf("the variable's destructor finds: %y\n", get_app_registry("exit-a-text").className()); }
}

our *Holder keep;
