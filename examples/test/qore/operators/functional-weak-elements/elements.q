# fixture of functional-weak-elements.qtest: map, select and the hash maps over typed lists whose elements are weak
# references, with a call in the body; every target that is a hash or a list is an entry of the global hash targets,
# which gets a new key for each target and loses none until the process ends (a weak assignment from a variable that
# shares its hash or list gives the variable a copy of its own and designates the copy: another holder of the old
# value does not keep the target)

%modern
%allow-weak-references

hashdecl Pair {
    string k;
    int a;
}

class Item {
    public {
        string k;
        int a;
    }

    constructor(string k, int a) {
        self.k = k;
        self.a = a;
    }
}

int calls = 0;

# the targets of the weak references (hashes and lists), held until the process ends
our hash<auto> targets = {};

# a call in the body
int sub f() {
    ++calls;
    return 0;
}

sub hash_auto() {
    hash<auto> h1 = {"k": "x", "a": 1};
    hash<auto> h2 = {"k": "y", "a": 2};
    targets{"hash_auto.h1"} = h1;
    targets{"hash_auto.h2"} = h2;
    list<hash<auto>> l = (h1, h2);
    l[0] := targets{"hash_auto.h1"};
    l[1] := targets{"hash_auto.h2"};
    printf("hash<auto> map: %y\n", map $1.a + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("hash<auto> map-select: %y\n", map $1.a + f(), l, $1.a + f() > 0);
    printf("hash<auto> hash map: %y\n", map {$1.k: $1.a + f()}, l);
    printf("hash<auto> hash map select: %y\n", map {$1.k: $1.a + f()}, l, $1.a + f() > 1);
    printf("hash<auto> element: %y\n", map ($1 + {"c": f()}), l);
    printf("held: %y %y\n", targets{"hash_auto.h1"}.a, targets{"hash_auto.h2"}.a);
}

sub hash_int() {
    hash<string, int> h1 = {"a": 1, "b": 10};
    hash<string, int> h2 = {"a": 2, "b": 20};
    targets{"hash_int.h1"} = h1;
    targets{"hash_int.h2"} = h2;
    list<hash<string, int>> l = (h1, h2);
    l[0] := targets{"hash_int.h1"};
    l[1] := targets{"hash_int.h2"};
    printf("hash<string, int> map: %y\n", map $1.a + $1.b + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("hash<string, int> map-select: %y\n", map $1.b + f(), l, $1.a + f() > 0);
    printf("hash<string, int> hash map: %y\n", map {$1.a.toString(): $1.b + f()}, l);
    printf("hash<string, int> hash map select: %y\n", map {$1.a.toString(): $1.b + f()}, l, $1.b + f() > 10);
    printf("hash<string, int> truth: %y\n", map ($1.a + f() ? "t" : "f"), l);
    printf("held: %y %y\n", targets{"hash_int.h1"}.a, targets{"hash_int.h2"}.a);
}

sub hash_decl() {
    hash<Pair> p1 = <Pair>{"k": "x", "a": 1};
    hash<Pair> p2 = <Pair>{"k": "y", "a": 2};
    targets{"hash_decl.p1"} = p1;
    targets{"hash_decl.p2"} = p2;
    list<hash<Pair>> l = (p1, p2);
    l[0] := targets{"hash_decl.p1"};
    l[1] := targets{"hash_decl.p2"};
    printf("hash<Pair> map: %y\n", map $1.a + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("hash<Pair> map-select: %y\n", map $1.k + f().toString(), l, $1.a + f() > 0);
    printf("hash<Pair> hash map: %y\n", map {$1.k: $1.a + f()}, l);
    printf("hash<Pair> hash map select: %y\n", map {$1.k: $1.a + f()}, l, $1.a + f() > 1);
    printf("held: %y %y\n", targets{"hash_decl.p1"}.a, targets{"hash_decl.p2"}.a);
}

sub list_list() {
    list<int> m1 = (1, 10);
    list<int> m2 = (2, 20);
    targets{"list_list.m1"} = m1;
    targets{"list_list.m2"} = m2;
    list<list<int>> l = (m1, m2);
    l[0] := targets{"list_list.m1"};
    l[1] := targets{"list_list.m2"};
    printf("list<list<int>> map: %y\n", map $1[0] + $1[1] + f(), l);
    # no select row: an index of a weak list element through a map over an inner select is an older fault of the
    # index operation of the IR interpreter
    printf("list<list<int>> map-select: %y\n", map $1[1] + f(), l, $1[0] + f() > 0);
    printf("list<list<int>> hash map: %y\n", map {$1[0].toString(): $1[1] + f()}, l);
    printf("list<list<int>> hash map select: %y\n", map {$1[0].toString(): $1[0] + f()}, l, $1[1] + f() > 10);
    printf("held: %y %y\n", targets{"list_list.m1"}[0], targets{"list_list.m2"}[0]);
}

sub object_list() {
    Item o1("x", 1);
    Item o2("y", 2);
    list<auto> keep = (o1, o2);
    list<Item> l = (o1, o2);
    l[0] := o1;
    l[1] := o2;
    printf("Item map: %y\n", map $1.a + f(), l);
    printf("Item select: %y\n", (map $1.k, (select l, $1.a + f() > 1)));
    printf("Item map-select: %y\n", map $1.k + f().toString(), l, $1.a + f() > 0);
    printf("Item hash map: %y\n", map {$1.k: $1.a + f()}, l);
    printf("Item hash map select: %y\n", map {$1.k: $1.a + f()}, l, $1.a + f() > 1);
    printf("held: %y %y\n", keep[0].a, keep[1].a);
}

sub auto_list() {
    hash<auto> h1 = {"k": "x", "a": 1};
    hash<auto> h2 = {"k": "y", "a": 2};
    targets{"auto_list.h1"} = h1;
    targets{"auto_list.h2"} = h2;
    list<auto> l = (h1, h2);
    l[0] := targets{"auto_list.h1"};
    l[1] := targets{"auto_list.h2"};
    printf("list<auto> map: %y\n", map $1.a + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("list<auto> map-select: %y\n", map $1.a + f(), l, $1.a + f() > 0);
    printf("list<auto> hash map: %y\n", map {$1.k: $1.a + f()}, l);
    printf("list<auto> hash map select: %y\n", map {$1.k: $1.a + f()}, l, $1.a + f() > 1);
    printf("held: %y %y\n", targets{"auto_list.h1"}.a, targets{"auto_list.h2"}.a);
}

sub optional_hash() {
    hash<string, int> h1 = {"a": 1, "b": 10};
    hash<string, int> h2 = {"a": 2, "b": 20};
    targets{"optional_hash.h1"} = h1;
    targets{"optional_hash.h2"} = h2;
    list<*hash<string, int>> l = (h1, h2);
    l[0] := targets{"optional_hash.h1"};
    l[1] := targets{"optional_hash.h2"};
    printf("*hash map: %y\n", map $1.a + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("*hash map-select: %y\n", map $1.b + f(), l, $1.a + f() > 0);
    printf("*hash hash map: %y\n", map {$1.a.toString(): $1.b + f()}, l);
    printf("*hash hash map select: %y\n", map {$1.a.toString(): $1.b + f()}, l, $1.b + f() > 10);
    printf("held: %y %y\n", targets{"optional_hash.h1"}.a, targets{"optional_hash.h2"}.a);
}

sub union_hash() {
    hash<string, int> h1 = {"a": 1, "b": 10};
    hash<string, int> h2 = {"a": 2, "b": 20};
    targets{"union_hash.h1"} = h1;
    targets{"union_hash.h2"} = h2;
    list<union<hash<string, int>, int>> l = (h1, h2);
    l[0] := targets{"union_hash.h1"};
    l[1] := targets{"union_hash.h2"};
    printf("union map: %y\n", map $1.a + f(), l);
    # no map over an inner select: a key read from a weak hash element through the inner stage is an older fault of
    # the compiled code
    printf("union map-select: %y\n", map $1.b + f(), l, $1.a + f() > 0);
    printf("union hash map: %y\n", map {$1.a.toString(): $1.b + f()}, l);
    printf("union hash map select: %y\n", map {$1.a.toString(): $1.b + f()}, l, $1.b + f() > 10);
    printf("held: %y %y\n", targets{"union_hash.h1"}.a, targets{"union_hash.h2"}.a);
}

# the loops over a list of a type parameter (no map over an inner select, as above)
list<auto> sub gen_rows<T>(list<T> l) {
    return (
        (map $1.a + f(), l),
        (map $1.a + f(), l, $1.a + f() > 0),
        (map {$1.k: $1.a + f()}, l),
        (map {$1.k: $1.a + f()}, l, $1.a + f() > 1),
    );
}

list<auto> sub gen_opt_rows<T>(list<*T> l) {
    return (
        (map $1.a + f(), l),
        (map $1.a + f(), l, $1.a + f() > 0),
        (map {$1.k: $1.a + f()}, l),
        (map {$1.k: $1.a + f()}, l, $1.a + f() > 1),
    );
}

sub generic() {
    hash<auto> h1 = {"k": "x", "a": 1};
    hash<auto> h2 = {"k": "y", "a": 2, "b": 3};
    targets{"generic.h1"} = h1;
    targets{"generic.h2"} = h2;
    list<hash<auto>> l = (h1, h2);
    l[0] := targets{"generic.h1"};
    l[1] := targets{"generic.h2"};
    printf("T: %y\n", gen_rows<hash<auto>>(l));
    list<*hash<auto>> ol = (h1, h2);
    ol[0] := targets{"generic.h1"};
    ol[1] := targets{"generic.h2"};
    printf("*T: %y\n", gen_opt_rows<hash<auto>>(ol));
    printf("held: %y %y\n", targets{"generic.h1"}.a, targets{"generic.h2"}.a);
}

# a call that raises at the second element
int sub g(int a) {
    if (a == 2) {
        throw "STOP", "second";
    }
    return 0;
}

sub raising() {
    hash<auto> h1 = {"k": "x", "a": 1};
    hash<auto> h2 = {"k": "y", "a": 2};
    hash<auto> h3 = {"k": "z", "a": 3};
    targets{"raising.h1"} = h1;
    targets{"raising.h2"} = h2;
    targets{"raising.h3"} = h3;
    list<hash<auto>> l = (h1, h2, h3);
    l[0] := targets{"raising.h1"};
    l[1] := targets{"raising.h2"};
    l[2] := targets{"raising.h3"};
    try { printf("%y\n", map $1.a + g($1.a), l); } catch (hash<ExceptionInfo> ex) { printf("map: %s\n", ex.err); }
    # the result of the select, a statement of its own, is counted, not given to a call (no foreach directly over
    # the select: a key read from a weak hash element in its condition is an older fault of the compiled code)
    try {
        list<auto> r = (select l, $1.a + g($1.a) > 0);
        int n = 0;
        foreach auto v in (r) {
            if (v) {
                ++n;
            }
        }
        printf("%d\n", n);
    } catch (hash<ExceptionInfo> ex) {
        printf("select: %s\n", ex.err);
    }
    try { printf("%y\n", map $1.a, l, $1.a + g($1.a) > 0); } catch (hash<ExceptionInfo> ex) {
        printf("map-select: %s\n", ex.err);
    }
    try { printf("%y\n", map {$1.k: $1.a + g($1.a)}, l); } catch (hash<ExceptionInfo> ex) {
        printf("hash map: %s\n", ex.err);
    }
    try { printf("%y\n", map {$1.k: $1.a}, l, $1.a + g($1.a) > 0); } catch (hash<ExceptionInfo> ex) {
        printf("hash map select: %s\n", ex.err);
    }
    printf("after: %y\n", map $1.a + f(), l);
    printf("held: %y %y %y\n", targets{"raising.h1"}.a, targets{"raising.h2"}.a, targets{"raising.h3"}.a);
}

# a value of another type than the declared type of the expression (an override): the loops that give up the
# direct form raise as the AST interpreter does when the value is stored in the result
class Base {
    int m(auto x) {
        return 1;
    }
}

class Override inherits Base {
    auto m(auto x) {
        return "e" + x;
    }
}

sub declared_type(Base b, list<auto> la, list<int> li) {
    try { printf("%y\n", map b.m($1), la); } catch (hash<ExceptionInfo> ex) { printf("map auto: %s\n", ex.err); }
    try { printf("%y\n", map b.m($1), li); } catch (hash<ExceptionInfo> ex) { printf("map int: %s\n", ex.err); }
    try { printf("%y\n", map b.m($1), la, $1 > 0); } catch (hash<ExceptionInfo> ex) {
        printf("map-select auto: %s\n", ex.err);
    }
    try { printf("%y\n", map b.m($1), li, $1 > 0); } catch (hash<ExceptionInfo> ex) {
        printf("map-select int: %s\n", ex.err);
    }
    try { printf("%y %y\n", map b.m($1), la, map b.m($1), li, $1 > 0); } catch (hash<ExceptionInfo> ex) {
        printf("both: %s\n", ex.err);
    }
}

# a function that returns no value: a call in the condition of a loop
*int sub no_value() {
    return;
}

# the type of the result of a map with select whose condition calls a function: the type that the AST interpreter
# gives it, also when it is empty
sub result_types() {
    list<int> li = (1, 2);
    list<float> lf = (1.5, 2.5);
    list<bool> lb = (True, False);
    list<string> ls = ("a", "b");
    printf("%s %s %s %s\n", (map $1, li, no_value() == 1).fullType(), (map $1, lf, no_value() == 1).fullType(),
        (map $1, lb, no_value() == 1).fullType(), (map $1, ls, no_value() == 1).fullType());
    printf("%s %s %s %s\n", (map $1, li, no_value() != 1).fullType(), (map $1, lf, no_value() != 1).fullType(),
        (map $1, lb, no_value() != 1).fullType(), (map $1, ls, no_value() != 1).fullType());
    printf("%s %s\n", (map $1 + no_value(), li).fullType(), (map $1, li, no_value() == 1 || $1 > 1).fullType());
}

# an override that returns ints for a declared float: the values are converted in every mode; the AST interpreter
# gives the list the type of the values before their conversion, the compiled code the declared type, as the direct
# form of the loop does (the label lines are checked per mode by the test)
class FloatBase {
    float m(auto x) {
        return 1.0;
    }
}

class IntOverride inherits FloatBase {
    auto m(auto x) {
        return 3;
    }
}

sub converted_type(FloatBase b, list<int> l) {
    list<auto> r = map b.m($1), l;
    printf("%y\n", r);
    printf("converted label: %s\n", r.fullType());
    list<auto> rs = map b.m($1), l, $1 > 0;
    printf("%y\n", rs);
    printf("converted select label: %s\n", rs.fullType());
}

hash_auto();
hash_int();
hash_decl();
list_list();
object_list();
auto_list();
optional_hash();
union_hash();
generic();
raising();
declared_type(new Override(), (1, 2), (1, 2));
declared_type(new Base(), (1, 2), (1, 2));
result_types();
converted_type(new IntOverride(), (1, 2, 3));
printf("calls: %d\n", calls);
