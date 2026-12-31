# fixture of list-changed-in-loop-forms.qtest: loops whose compiled form the test reads; it is only compiled

%modern
%allow-weak-references

class Holder {
    public {
        list<int> l = (1, 2, 3, 4);
    }
    touch() {
        l += 5;
    }
}

# the body calls a method, which can change the list
int sub gate_changing(Holder h) {
    int s = 0;
    foreach int v in (h.l) {
        s += v;
        h.touch();
    }
    return s;
}

# the body changes nothing
int sub gate_inert(list<int> l) {
    int s = 0;
    foreach int v in (l) {
        s += v;
    }
    return s;
}

# bounded reads of a list in a for loop
int sub bounded_changing(list<int> l, Holder h) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
        h.touch();
    }
    return s;
}

int sub bounded_inert(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        # an element is added through a local declared int (the fused AddAssignLocalInt): += of an element itself is
        # the general operation
        int v = l[i];
        s += v;
    }
    return s;
}

# reads of a list of strings in a for loop: a string element can be another value than declared, and an operator can
# run a module's code on it, so even a body that changes nothing keeps the check of each read
int sub borrowed_changing(list<string> l, Holder h) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (l[i] == "b") {
            ++s;
        }
        h.touch();
    }
    return s;
}

int sub borrowed_inert(list<string> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (l[i] == "b") {
            ++s;
        }
    }
    return s;
}

# the size of a list read in the condition of a while loop
int sub size_changing(list<int> l, Holder h) {
    int i = 0;
    while (i < l.size()) {
        h.touch();
        ++i;
    }
    return i;
}

int sub size_inert(list<int> l) {
    int i = 0;
    while (i < l.size()) {
        ++i;
    }
    return i;
}

# the size of a string read in the condition of a while loop
int sub string_changing(string str, Holder h) {
    int i = 0;
    while (i < str.size()) {
        h.touch();
        ++i;
    }
    return i;
}

int sub string_inert(string str) {
    int i = 0;
    while (i < str.size()) {
        ++i;
    }
    return i;
}

class WeakHolder {
    public {
        list<int> w;
    }
}

# a list variable that a weak assignment takes: its reads keep the check, with a second list in the loop as well
int sub weak_source_two() {
    list<int> a = (1, 2);
    list<int> b = (3,);
    int s = 0;
    for (int i = 0; i < a.size(); ++i) {
        s += a[i] + b.size();
    }
    WeakHolder h();
    h.w := a;
    return s;
}

# $# in the loop changes nothing: the sizes are read before the loop, where the second list's load after the first one
# keeps the check of each read
int sub element_two() {
    list<int> a = (1, 2);
    list<int> b = (3,);
    int s = 0;
    foreach int v in ((1, 2)) {
        for (int i = 0; i < a.size(); ++i) {
            s += a[i] + b.size() + $# + v;
        }
    }
    return s;
}

# a foreach over a list of strings and select over one: a string element is used as it is (not converted), so the
# loops are iterated as the AST interpreter iterates them; the same loops over a list of ints are the controls
int sub foreach_string(list<string> l) {
    int s = 0;
    foreach string v in (l) {
        if (v == "b") {
            ++s;
        }
    }
    return s;
}

int sub select_string(list<string> l) {
    return (select l, $1 == "b").size();
}

int sub select_int(list<int> l) {
    return (select l, $1 == 2).size();
}

# the bitwise operators and the equality operators apply a module's operation to a value of the module's type: a loop
# keeps its state with & | ^ ~ only over int literals and int locals, and with == != === !== only when one operand is a
# scalar literal or a scalar local; each form has a control beside it
list<int> sub map_and(list<int> l, auto opt) {
    return map $1 & opt, l;
}

list<int> sub map_and_control(list<int> l, int opt) {
    return map $1 + opt, l;
}

list<int> sub map_not(list<int> l, list<int> m) {
    return map ~m[0], l;
}

# ~ is decided from the parse, which knows a value only of a literal (a local, a parameter or an element takes the
# general operation, which the optimizer may make native later)
list<int> sub map_not_control(list<int> l, int k) {
    return map ~5 + k, l;
}

int sub eq_elems(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (l[i] == l[0]) {
            ++s;
        }
    }
    return s;
}

int sub eq_elems_control(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        # an element compared directly is the general comparison (eq.any): it is taken through an int local
        int v = l[i];
        if (v == 2) {
            ++s;
        }
    }
    return s;
}

# a bit operation over an int local that the parser cannot prove assigned, an equality with an int local whose load
# the optimizer replaces with the value stored, and queries of a string: the loops keep their state
int sub bit_flags(list<int> l) {
    int flags;
    int i = 0;
    while (i < l.size()) {
        flags = flags | 1;
        ++i;
    }
    return flags + i;
}

int sub eq_promoted(list<int> m, int p) {
    int k = p + 1;
    int s = 0;
    for (int i = 0; i < m.size(); ++i) {
        int v = m[i];
        if (v == k) {
            ++s;
        }
    }
    return s;
}

int sub string_query(string text, string needle, list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (text.contains(needle)) {
            int p = text.find(needle);
            s += p;
        }
    }
    return s;
}

# a method of a string that is not one of the queries: the loop does not keep its state (string_query is the control)
int sub string_query_other(string text, list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += text.lwr().size();
    }
    return s;
}

# each query of a string in loops that keep their state: plain, in a try block in the loop and in a loop in a try
# block (the calls are then invoked with a handler)
int sub string_queries(string text, string needle, list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += text.size() + text.strlen() + text.length() + (text.empty() ? 1 : 2) + (text.val() ? 3 : 4)
            + (text.contains(needle) ? 5 : 6) + (text.startsWith(needle) ? 7 : 8) + (text.endsWith(needle) ? 9 : 10)
            + text.find(needle) + text.find(needle, i) + text.rfind(needle) + text.rfind(needle, i);
    }
    return s;
}

int sub string_queries_try(string text, string needle, list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        try {
            s += text.size() + text.strlen() + text.length() + (text.empty() ? 1 : 2) + (text.val() ? 3 : 4)
                + (text.contains(needle) ? 5 : 6) + (text.startsWith(needle) ? 7 : 8)
                + (text.endsWith(needle) ? 9 : 10) + text.find(needle) + text.find(needle, i) + text.rfind(needle)
                + text.rfind(needle, i);
        } catch (hash<ExceptionInfo> ex) {
            s = -1;
        }
    }
    return s;
}

int sub string_queries_in_try(string text, string needle, list<int> l) {
    int s = 0;
    try {
        foreach int i in (l) {
            if (text.contains(needle) && text.startsWith(needle) == text.endsWith(needle)) {
                s += text.find(needle, i) + text.rfind(needle) + text.size();
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        s = -1;
    }
    return s;
}

# queries of string locals that the loop assigns: the optimizer may give the query the stored value
int sub string_stored_queries(string s, string x, list<int> l) {
    int r = 0;
    string t;
    for (int i = 0; i < l.size(); ++i) {
        t = "xb";
        if (t.contains("b")) {
            ++r;
        }
        t = s + "q";
        r += t.size();
        string q = s;
        if (q.endsWith(x)) {
            r += 10;
        }
    }
    return r;
}

# the size of a list that may be no value: the parser leaves the method to the value
int sub maybe_list_size(*list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += i;
    }
    return s;
}

# operators in a loop that reads the size of a list in its condition: the size is kept only if each operator has
# operands that are lowered to a native int or float operation; an operation over other values can apply a module's
# operation
int sub op_native(list<int> l, int a, float f) {
    int i = 0;
    int s = 0;
    float g = 0.0;
    while (i < l.size()) {
        # a compound assignment keeps the state only in its fused forms: the operators are taken through an int local;
        # the unary minus of a parameter is decided from the parse, which does not know that it has a value
        int t = a * 2 - (a << 1);
        s += t;
        g += f * 2.0;
        if (a < 3 && f != 1.5) {
            ++s;
        }
        ++i;
    }
    return s + g.toInt();
}

int sub op_elem_add(list<int> l, int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        s += l[a] + l[0];
        ++i;
    }
    return s;
}

int sub op_float_elem(list<int> l, int a) {
    int i = 0;
    float f = 0.0;
    while (i < l.size()) {
        f += l[a];
        ++i;
    }
    return f.toInt() + i;
}

int sub op_string_eq(list<int> l, string a, string b) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        if (a == b) {
            ++s;
        }
        ++i;
    }
    return s + i;
}

int sub op_bool_eq(list<int> l, bool a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        if (a == True) {
            ++s;
        }
        ++i;
    }
    return s + i;
}

int sub op_unary_opt(list<int> l, *int a) {
    int i = 0;
    auto x;
    while (i < l.size()) {
        x = -a;
        ++i;
    }
    return i + (x ?? 0);
}

int sub op_opt_lt(list<int> l, *int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        if (a < 5) {
            ++s;
        }
        ++i;
    }
    return s + i;
}

enum FE : float {
    HALF = 0.5,
}

enum IE {
    X = 4,
}

enum SE : string {
    X = "k",
}

# enum constants are no scalar literals in a loop that keeps its state
int sub enum_fadd(list<int> l) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += FE::HALF;
        ++i;
    }
    return sum.toInt();
}

int sub enum_assign(list<int> l) {
    int i = 0;
    int r = 0;
    while (i < l.size()) {
        r = IE::X;
        ++i;
    }
    return r;
}

int sub enum_key(list<int> l) {
    hash<string, int> h = {"k": 2};
    int i = 0;
    int r = 0;
    while (i < l.size()) {
        r = h{SE::X};
        ++i;
    }
    return r;
}

# the bit operators over a local that may have no value (deleted after the loop) take the general operation
int sub bit_not_deleted(list<int> l, int a) {
    int i = 0;
    int r = 0;
    while (i < l.size()) {
        r = ~a;
        ++i;
    }
    delete a;
    return r;
}

int sub bit_and_deleted(list<int> l, int a) {
    int i = 0;
    int r = 0;
    while (i < l.size()) {
        r = a & 1;
        ++i;
    }
    delete a;
    return r;
}

# the bit operators over a parameter and a string query with an int literal argument keep the mark
int sub bit_param(list<int> l, int a, string s) {
    int i = 0;
    int r = 0;
    while (i < l.size()) {
        r = a & 1;
        r = s.find("b", 1);
        ++i;
    }
    return r;
}

# += of a local of no type in a foreach over a list of ints: no direct form
int sub int_add_auto_foreach(list<int> l) {
    int n = 0;
    auto a = 1;
    foreach int v in (l) {
        n += a;
    }
    return n;
}

# the native float add of a float local in a loop that keeps its state, and the forms that lose the mark
int sub fadd_local(list<int> l, float v) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += v;
        ++i;
    }
    return sum.toInt();
}

int sub fadd_expr(list<int> l, float v, float m) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        float diff = v - m;
        sum += diff * diff + 0.5;
        sum += 1.5;
        ++i;
    }
    return sum.toInt();
}

int sub fadd_try(list<int> l, float v) {
    int i = 0;
    float sum = 0.0;
    try {
        while (i < l.size()) {
            sum += v * v;
            ++i;
        }
    } catch (hash<ExceptionInfo> ex) {
        return -1;
    }
    return sum.toInt();
}

int sub fadd_foreach(list<float> l) {
    float sum = 0.0;
    foreach float v in (l) {
        sum += v;
    }
    return sum.toInt();
}

int sub fadd_div(list<int> l, float v, float w) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += v / w;
        ++i;
    }
    return sum.toInt();
}

int sub fadd_neg(list<int> l, float v) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += -v;
        ++i;
    }
    return sum.toInt();
}

int sub fadd_int(list<int> l, int a) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += a;
        ++i;
    }
    return sum.toInt();
}

int sub fadd_deleted(list<int> l, float v) {
    int i = 0;
    float sum = 0.0;
    while (i < l.size()) {
        sum += v;
        ++i;
    }
    int r = sum.toInt();
    delete sum;
    return r;
}

int sub fadd_value_used(list<int> l, float v) {
    int i = 0;
    float sum = 0.0;
    float last = 0.0;
    while (i < l.size()) {
        last = (sum += v);
        ++i;
    }
    return last.toInt();
}

int sub int_change_forms(list<int> l, int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        s += a;
        s -= 1;
        s += 2;
        ++i;
    }
    return s;
}

# an index that counts down below 0 in a loop whose condition reads the list's size: each read keeps its check
int sub dec_index(list<int> l) {
    int i = l.size() - 1;
    int s = 0;
    while (i < l.size() && i > -3) {
        int v = l[i];
        s += v;
        --i;
    }
    return s;
}

# -- of an int local in both forms, whose value is not used
int sub int_dec_forms(list<int> l) {
    int i = 0;
    int s = 10;
    while (i < l.size()) {
        --s;
        s--;
        ++i;
    }
    return s;
}

int sub int_mul_assign(list<int> l, int a) {
    int i = 0;
    int s = 1;
    while (i < l.size()) {
        s *= a;
        ++i;
    }
    return s;
}

int sub int_body_local(list<int> l, int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        int k = a * 2;
        s += k;
        ++i;
    }
    return s;
}

int sub string_body_local(list<int> l, string a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        string k = a;
        if (k == a) {
            ++s;
        }
        ++i;
    }
    return s;
}

int sub try_elem(list<int> l) {
    int s = 0;
    try {
        for (int i = 0; i < l.size(); ++i) {
            s += l[i];
        }
    } catch (hash<ExceptionInfo> ex) {
        return -1;
    }
    return s;
}

int sub try_div(list<int> l, int a, int b) {
    int i = 0;
    int s = 0;
    try {
        while (i < l.size()) {
            int q = a / b;
            s += q;
            ++i;
        }
    } catch (hash<ExceptionInfo> ex) {
        return -1;
    }
    return s;
}

int sub mixed_cond(list<int> l, bool c) {
    int i = 0;
    softstring s = "";
    while (i < l.size()) {
        s = c ? 1 : "a";
        ++i;
    }
    return i + s.size();
}

int sub int_add_auto(list<int> l) {
    int i = 0;
    int n = 0;
    auto a = 1;
    while (i < l.size()) {
        n += a;
        ++i;
    }
    return n;
}

int sub int_add_auto_for(list<int> l) {
    int n = 0;
    auto a = 1;
    for (int i = 0; i < l.size(); ++i) {
        n += a;
    }
    return n;
}

int sub plus_unary(list<int> l, int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        s = +a;
        ++i;
    }
    return s;
}

int sub mod_float(list<int> l, float f) {
    int i = 0;
    float s = 0.0;
    while (i < l.size()) {
        s = f % 2;
        ++i;
    }
    return s.toInt();
}

printf("%d %d\n", gate_changing(new Holder()), gate_inert((1, 2)));
printf("%d %d %d %d %d %d %d %d\n", bounded_changing((1, 2), new Holder()), bounded_inert((1, 2)),
    borrowed_changing(("a", "b"), new Holder()), borrowed_inert(("a", "b")), size_changing((1, 2), new Holder()),
    size_inert((1, 2)), string_changing("ab", new Holder()), string_inert("ab"));
printf("%d %d\n", weak_source_two(), element_two());
printf("%d %d %d\n", foreach_string(("a", "b")), select_string(("a", "b")), select_int((1, 2)));
printf("%y %y %y %y %d %d\n", map_and((1, 2), 3), map_and_control((1, 2), 3), map_not((1, 2), (4,)),
    map_not_control((1, 2), 4), eq_elems((1, 2)), eq_elems_control((1, 2)));
printf("%d %d %d %d\n", bit_flags((1, 2)), eq_promoted((1, 2), 1), string_query("abc", "c", (1, 2)),
    string_query_other("abc", (1, 2)));
printf("%d %d %d %d %d %d %d\n", string_queries("abcab", "ab", (1, 2, 3)), string_queries("", "x", (1,)),
    string_queries_try("abcab", "ab", (1, 2, 3)), string_queries_try("xyz", "q", (1, 2)),
    string_queries_in_try("abcab", "ab", (0, 1, 2)), maybe_list_size((1, 2, 3)), maybe_list_size());
printf("%d %d\n", string_stored_queries("ab", "b", (1, 2)), string_stored_queries("", "z", (1,)));
printf("%d %d %d %d %d %d %d %d\n", op_native((1, 2), 1, 2.5), op_elem_add((1, 2), 1), op_float_elem((1, 2), 0),
    op_string_eq((1, 2), "a", "a"), op_bool_eq((1, 2), True), op_unary_opt((1, 2), 3), op_unary_opt((1,)),
    op_opt_lt((1, 2), 1));
printf("%d %d %d %d %d %d %d %d %d\n", fadd_local((1, 2), 1.5), fadd_expr((1, 2), 3.0, 1.0), fadd_try((1, 2), 2.0),
    fadd_foreach((1.5, 2.5)), fadd_div((1, 2), 3.0, 1.5), fadd_neg((1, 2), 1.0), fadd_int((1, 2), 2),
    fadd_deleted((1, 2), 1.5), fadd_value_used((1, 2), 1.0));
printf("%d %d %d %d %d %d %d %d %d\n", int_change_forms((1, 2), 3), int_mul_assign((1, 2), 3),
    int_body_local((1, 2), 3), string_body_local((1, 2), "a"), try_elem((1, 2)), try_div((1, 2), 6, 3),
    mixed_cond((1, 2), True), plus_unary((1, 2), 4), mod_float((1, 2), 5.0));
printf("%d %d %d %d %d %d %d\n", int_add_auto((1, 2)), int_add_auto_for((1, 2)), int_add_auto_foreach((1, 2)),
    enum_fadd((1, 2)), enum_assign((1, 2)), bit_not_deleted((1, 2), 3), bit_param((1, 2), 3, "abc"));
printf("%d %d\n", enum_key((1, 2)), bit_and_deleted((1, 2), 3));
# each comparison operator over int, float and untyped operands, outside and inside a loop
list<bool> sub compare_forms(int a, int b, float x, float y, auto u, auto v) {
    return (a == b, a != b, a < b, a <= b, a > b, a >= b, x == y, x != y, x < y, x <= y, x > y, x >= y, u == v,
        u != v, u < v, u <= v, u > v, u >= v);
}

int sub compare_loop(list<int> l, int a) {
    int i = 0;
    int n = 0;
    while (i < l.size()) {
        if (l[i] != a) {
            ++n;
        }
        if (l[i] == a) {
            n += 10;
        }
        ++i;
    }
    return n;
}
printf("%d %d\n", int_dec_forms((1, 2)), dec_index((1, 2, 3)));
# the forms that the rows above take through an int local, by their results: an element or a call result added
# with +=, an element compared with ==, the unary minus of a parameter and ~ of a parameter (the general operations)
int sub old_bounded(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}

int sub old_eq_elem(list<int> l, int k) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (l[i] == k) {
            ++s;
        }
    }
    return s;
}

int sub old_query(string text, string needle, list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (text.contains(needle)) {
            s += text.find(needle);
        }
    }
    return s;
}

int sub old_dec_index(list<int> l) {
    int i = l.size() - 1;
    int s = 0;
    while (i < l.size() && i > -3) {
        s += l[i];
        --i;
    }
    return s;
}

int sub old_unary(list<int> l, int a) {
    int i = 0;
    int s = 0;
    while (i < l.size()) {
        s += a * 2 - (a << 1) + -a;
        ++i;
    }
    return s;
}

list<int> sub old_map_not(list<int> l, int k) {
    return map ~k, l;
}
printf("%d %d %d %d %d %d %y\n", old_bounded((1, 2, 3)), old_eq_elem((1, 2, 2), 2), old_eq_elem((1, 2, 2), 3),
    old_query("abcb", "b", (1, 2)), old_dec_index((1, 2, 3)), old_unary((1, 2), 3), old_map_not((1, 2), 5));
printf("%y %y %d\n", compare_forms(1, 0, 1.0, 0.0, 1, 0), compare_forms(2, 2, 2.0, 2.0, 2, 2), compare_loop((1, 2, 3), 2));

# the functional operators that read only the index or constants: over a list whose elements can hold an object the
# loop releases an element where it reads it, so it takes the general form; over ints and strings the direct one
class LO {
}
list<int> sub fm_auto(list<auto> l) { return map $#, l; }
list<int> sub fm_obj(list<LO> l) { return map $#, l; }
list<int> sub fm_int(list<int> l) { return map $#, l; }
list<int> sub fm_string(list<string> l) { return map $#, l; }
list<bool> sub fm_exists_auto(list<auto> l) { return map !exists $1, l; }
int sub fs_auto(list<auto> l) { return (select l, $# > 0).size(); }
int sub fs_obj(list<LO> l) { return (select l, $# > 0).size(); }
int sub fs_int(list<int> l) { return (select l, $# > 0).size(); }
int sub fs_string(list<string> l) { return (select l, $# > 0).size(); }
int sub fs_nothing(list<int> l) { return (select l, NOTHING).size(); }
int sub fs_try(list<int> l) {
    int n = 0;
    try {
        n = (select l, $# > 0).size();
    } catch () {
    }
    return n;
}
list<int> sub fms_auto(list<auto> l) { return map $#, l, $# > 0; }
list<int> sub fms_obj(list<LO> l) { return map $#, l, $# > 0; }
list<int> sub fms_int(list<int> l) { return map $#, l, $# > 0; }
list<int> sub fms_string(list<string> l) { return map $#, l, $# > 0; }
int sub fhm_auto(list<auto> l) { return (map {"k": $#}, l).size(); }
int sub fhm_obj(list<LO> l) { return (map {"k": $#}, l).size(); }
int sub fhm_int(list<int> l) { return (map {"k": $#}, l).size(); }
int sub fhm_string(list<string> l) { return (map {"k": $#}, l).size(); }
int sub fhms_auto(list<auto> l) { return (map {"k": $#}, l, $# > 0).size(); }
int sub fhms_obj(list<LO> l) { return (map {"k": $#}, l, $# > 0).size(); }
int sub fhms_int(list<int> l) { return (map {"k": $#}, l, $# > 0).size(); }
int sub fhms_string(list<string> l) { return (map {"k": $#}, l, $# > 0).size(); }
int sub fhms_nothing(list<int> l) { return (map {"k": $#}, l, NOTHING).size(); }
auto sub ffl_auto(list<auto> l) { return foldl 1, l; }
auto sub ffl_obj(list<LO> l) { return foldl 1, l; }
auto sub ffl_int(list<int> l) { return foldl 1, l; }
auto sub ffr_auto(list<auto> l) { return foldr 1, l; }
auto sub ffr_int(list<int> l) { return foldr 1, l; }
printf("%y %y %y %y %y\n", fm_auto((1, "a", NOTHING)), fm_obj((new LO(), new LO())), fm_int((1, 2)),
    fm_string(("a", "b")), fm_exists_auto((1, NOTHING, NULL)));
printf("%d %d %d %d %d %d\n", fs_auto((1, "a", NOTHING)), fs_obj((new LO(), new LO())), fs_int((1, 2)),
    fs_string(("a", "b")), fs_nothing((1, 2)), fs_try((1, 2, 3)));
printf("%y %y %y %y\n", fms_auto((1, "a", NOTHING)), fms_obj((new LO(), new LO())), fms_int((1, 2)),
    fms_string(("a", "b")));
printf("%d %d %d %d %d %d %d %d %d\n", fhm_auto((1, "a")), fhm_obj((new LO(),)), fhm_int((1, 2)), fhm_string(("a",)),
    fhms_auto((1, "a")), fhms_obj((new LO(), new LO())), fhms_int((1, 2)), fhms_string(("a", "b")),
    fhms_nothing((1, 2)));
printf("%y %y %y %y %y\n", ffl_auto((1, "a")), ffl_obj((new LO(), new LO())), ffl_int((1, 2)), ffr_auto((1, "a")),
    ffr_int((1, 2)));
# with a condition that the lowering takes natively, select, map with select and the hash map with select read the
# elements of a list of ints directly (controls)
int sub fc_select(list<int> l) { return (select l, $1 > 3).size(); }
list<int> sub fc_map_select(list<int> l) { return map $1, l, $1 > 3; }
int sub fc_hash_map_select(list<int> l) { return (map {"k": $1}, l, $1 > 3).size(); }
printf("%d %y %d\n", fc_select((1, 5, 7)), fc_map_select((1, 5, 7)), fc_hash_map_select((1, 5, 7)));

# int += of an operand of type int that the rule takes keeps the state (AddAssignInt of an int local that is assigned
# where it is read); an operand of another type, or a local that may have no value, does not
int sub add_elem(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}
int sub add_expr(list<int> l, int k) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        int v = l[i];
        s += v + k;
    }
    return s;
}
int sub add_query(list<int> l, string text) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += text.size();
    }
    return s;
}
int sub add_auto_elem(list<auto> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}
int sub add_unassigned(list<int> l, bool c) {
    int s;
    if (c) {
        s = 1;
    }
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}
printf("%d %d %d %d %d %d\n", add_elem((1, 2, 3)), add_expr((1, 2), 10), add_query((1, 2), "abc"),
    add_auto_elem((1, 2, 3)), add_unassigned((1, 2), True), add_unassigned((1, 2), False));

# the source of a call or of a conditional operator: a list of strings, whose type the loop knows from the
# declarations
list<string> sub strs() { return ("a", "b", "c"); }
list<int> sub fm_call() { return map $#, strs(); }
int sub fs_call() { return (select strs(), $# > 0).size(); }
list<int> sub fm_ternary(bool c, list<string> a, list<string> b) { return map $#, c ? a : b; }
int sub fs_ternary(bool c, list<string> a, list<string> b) { return (select (c ? a : b), $# > 0).size(); }
printf("%y %d %y %d\n", fm_call(), fs_call(), fm_ternary(False, ("a",), ("b", "c")),
    fs_ternary(True, ("a", "b"), ()));

# += of an int or float local with an element, also past the end of the list (NOTHING adds 0), with *int and *float
# locals keeps the state; in a try block, with a call that changes the list, a captured target, a target of
# another frame (\x) or a target that may have no value it does not
class Changer {
    public {
        list<int> l = (1, 2, 3);
    }
    int add() {
        l += 1;
        return 1;
    }
}
int sub pe_int_elem(list<int> l) {
    int s = 0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
        s += l[i + 5];
    }
    return s;
}
float sub pe_float_elem(list<float> l) {
    float s = 0.0;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
        s += l[i + 5];
    }
    return s;
}
float sub pe_float_int_elem(list<int> l) {
    float s = 0.5;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}
string sub pe_opt_locals(list<int> l, *int a, *float b) {
    int s = 0;
    float f = 0.0;
    for (int i = 0; i < l.size(); ++i) {
        s += a;
        f += b;
        f += a;
    }
    return sprintf("%d %y", s, f);
}
string sub pe_try(list<int> l, list<float> lf) {
    int s = 0;
    float f = 0.0;
    for (int i = 0; i < l.size(); ++i) {
        try {
            s += l[i];
            f += lf[i];
        } catch () {
        }
    }
    return sprintf("%d %y", s, f);
}
int sub pe_call_changes(Changer c) {
    int n = 0;
    for (int i = 0; i < c.l.size() && i < 10; ++i) {
        n += c.add();
    }
    return n;
}
int sub pe_captured(list<int> l) {
    int s = 0;
    code get = int sub () { return s; };
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return get();
}
sub pe_ref_add(reference<int> r, list<int> l) {
    for (int i = 0; i < l.size(); ++i) {
        r += l[i];
    }
}
int sub pe_ref(list<int> l) {
    int s = 0;
    pe_ref_add(\s, l);
    return s;
}
int sub pe_unassigned(list<int> l, bool c) {
    int s;
    if (c) {
        s = 1;
    }
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    return s;
}
printf("%d %y %y %s %s\n", pe_int_elem((1, 2, 3)), pe_float_elem((1.5, 2.5)), pe_float_int_elem((1, 2)),
    pe_opt_locals((1, 2), 3, 1.5), pe_opt_locals((1, 2), NOTHING, NOTHING));
printf("%s %d %d %d %d %d\n", pe_try((1, 2), (0.5, 1.5)), pe_call_changes(new Changer()), pe_captured((1, 2, 3)),
    pe_ref((4, 5)), pe_unassigned((1, 2), True), pe_unassigned((1, 2), False));
