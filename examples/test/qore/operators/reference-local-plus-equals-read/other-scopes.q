#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern
%enable-debug
%allow-weak-references

# the program of reference-local-plus-equals-read.qtest for += in code other than the plain statements of the scope that
# declares the local: a function that changes a top-level local, a try block, a catch block and an on_exit block; and for
# a destructor that gives the local a reference while += runs (qore#9670)

our auto weak;
auto t;
any u;

# a list that the weak reference designates and only the caller holds
list<auto> sub get_list() {
    list<auto> l = (1, "a");
    weak := l;
    return l;
}

sub show(string what, auto local, auto value) {
    printf("%s: %y %y %y\n", what, weak, local, value);
}

# the local and the weak reference are the same list, and the value, too, until the local is changed
sub in_function() {
    t = NOTHING;
    auto r = (t += get_list());
    t[0] = 9;
    show("function, auto", t, r);
    u = NOTHING;
    any s = (u += get_list());
    u[0] = 9;
    show("function, any", u, s);
}

sub in_blocks() {
    auto a;
    any b;
    {
        on_exit {
            auto r = (a += get_list());
            a[0] = 9;
            show("on_exit, auto", a, r);
        }
        on_exit {
            any r = (b += get_list());
            b[0] = 9;
            show("on_exit, any", b, r);
        }
    }
    a = NOTHING;
    b = NOTHING;
    try {
        throw "TEST";
    } catch (hash<ExceptionInfo> ex) {
        auto r = (a += get_list());
        a[0] = 9;
        show("catch, auto", a, r);
        any s = (b += get_list());
        b[0] = 9;
        show("catch, any", b, s);
    }
    a = NOTHING;
    b = NOTHING;
    try {
        auto r = (a += get_list());
        a[0] = 9;
        show("try, auto", a, r);
        any s = (b += get_list());
        b[0] = 9;
        show("try, any", b, s);
    } catch (hash<ExceptionInfo> ex) {
        rethrow;
    }
}

# the destructor of a value that += replaces makes the local a reference to an int variable: += changed the hash in
# place and has nothing to store, so the local keeps the reference and the variable its value
our int statement_target = 1;
any statement_local;
our int value_target = 1;
any value_local;

class StatementReference {
    destructor() {
        statement_local = \statement_target;
    }
}

class ValueReference {
    destructor() {
        value_local = \value_target;
    }
}

for (int i = 0; i < 3; ++i) {
    in_function();
    in_blocks();
}

{
    on_exit {
        auto r = (t += get_list());
        show("top-level on_exit", t, r);
    }
    t = NOTHING;
}

try {
    statement_local = {"a": new StatementReference()};
    statement_local += {"a": 2};
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
printf("statement: %y %y %s\n", statement_local, statement_target, statement_target.type());

try {
    value_local = {"a": new ValueReference()};
    any r = (value_local += {"a": 2});
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
printf("value: %y %y %s\n", value_local, value_target, value_target.type());

# the same for += in a function that does not declare the local
any function_statement_local;
any function_value_local;

class FunctionStatementReference {
    destructor() {
        function_statement_local = \statement_target;
    }
}

class FunctionValueReference {
    destructor() {
        function_value_local = \value_target;
    }
}

sub add_statement_in_function() {
    function_statement_local = {"a": new FunctionStatementReference()};
    function_statement_local += {"a": 2};
}

sub add_value_in_function() {
    function_value_local = {"a": new FunctionValueReference()};
    any r = (function_value_local += {"a": 2});
}

foreach code add in (\add_statement_in_function(), \add_value_in_function()) {
    try {
        add();
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}
printf("function: %y %y %s %s\n", function_statement_local, function_value_local, statement_target.type(),
    value_target.type());

# the destructor assigns another value to the local, which stays: the value of += is the changed hash
any any_statement;
any any_value;
auto auto_statement;
auto auto_value;
auto! strip_statement;
auto! strip_value;

sub assign(string name) {
    switch (name) {
        case "any statement": any_statement = 7; break;
        case "any value": any_value = 7; break;
        case "auto statement": auto_statement = 7; break;
        case "auto value": auto_value = 7; break;
        case "auto! statement": strip_statement = 7; break;
        case "auto! value": strip_value = 7; break;
    }
}

class Assigning {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        assign(name);
    }
}

for (int i = 0; i < 3; ++i) {
    any_statement = {"a": new Assigning("any statement"), "s": "x"};
    any_statement += {"a": 2};
    printf("any statement: %y\n", any_statement);
    any_value = {"a": new Assigning("any value"), "s": "x"};
    any r = (any_value += {"a": 2});
    printf("any value: %y %y\n", any_value, r);
    auto_statement = {"a": new Assigning("auto statement"), "s": "x"};
    auto_statement += {"a": 2};
    printf("auto statement: %y\n", auto_statement);
    auto_value = {"a": new Assigning("auto value"), "s": "x"};
    r = (auto_value += {"a": 2});
    printf("auto value: %y %y\n", auto_value, r);
    strip_statement = {"a": new Assigning("auto! statement"), "s": "x"};
    strip_statement += {"a": 2};
    printf("auto! statement: %y\n", strip_statement);
    strip_value = {"a": new Assigning("auto! value"), "s": "x"};
    r = (strip_value += {"a": 2});
    printf("auto! value: %y %y\n", strip_value, r);
    # in a try block, where an exception has a handler
    try {
        any_statement = {"a": new Assigning("any statement"), "s": "x"};
        any_statement += {"a": 2};
        any_value = {"a": new Assigning("any value"), "s": "x"};
        r = (any_value += {"a": 2});
        printf("in try: %y %y %y\n", any_statement, any_value, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    # a hash that is held twice is copied, and the destructor runs when the other holder releases it
    any other = {"a": new Assigning("any statement"), "s": "x"};
    any_statement = other;
    any_statement += {"a": 2};
    printf("copied: %y", any_statement);
    other = NOTHING;
    printf(" %y\n", any_statement);
    printf("list and string: ");
    any_statement = (1,);
    any_statement += (2, 3);
    any_value = "a";
    any_value += "b";
    printf("%y %y\n", any_statement, any_value);
}

# the destructor assigns another value to the local while the changed container has no other holder: the container is
# released then, with a value whose destructor raises an exception
class Throwing {
    destructor() {
        throw "THROWING", "destructor";
    }
}

for (int i = 0; i < 3; ++i) {
    try {
        any_statement = {"a": new Assigning("any statement"), "b": new Throwing(), "s": "x"};
        any_statement += {"a": 2};
        printf("not reached: %y\n", any_statement);
    } catch (hash<ExceptionInfo> ex) {
        printf("released: %s %y\n", ex.err, any_statement);
    }
    try {
        auto_statement = {"a": new Assigning("auto statement"), "b": new Throwing(), "s": "x"};
        auto_statement += {"a": 2};
        printf("not reached: %y\n", auto_statement);
    } catch (hash<ExceptionInfo> ex) {
        printf("released: %s %y\n", ex.err, auto_statement);
    }
    # a weak reference designates the container
    any_statement = {"a": new Assigning("any statement"), "s": "x"};
    weak := any_statement;
    any_statement += {"a": 2};
    printf("designated: %y\n", any_statement);
    any_value = {"a": new Assigning("any value"), "s": "x"};
    weak := any_value;
    any r = (any_value += {"a": 2});
    printf("designated: %y %y\n", any_value, r);
}

# the local holds an object, whose member the operation replaces
class Holder {
    public {
        any a;
    }
}

for (int i = 0; i < 3; ++i) {
    any_statement = new Holder();
    any_statement.a = new Assigning("any statement");
    any_statement += {"a": 2};
    printf("object: %y\n", any_statement);
    auto_value = new Holder();
    auto_value.a = new Assigning("auto value");
    any r = (auto_value += {"a": 2});
    printf("object: %y %y %y\n", auto_value, r.className(), r.a);
}
