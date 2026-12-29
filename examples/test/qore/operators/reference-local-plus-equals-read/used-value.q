# the value of += on an untyped local is the one that the local holds: a container that a weak reference designates is
# copied for the local, and the value of the operation is not another holder of the container (qore#9670)
%modern
%allow-weak-references

our auto weak;

list<auto> sub get_list() {
    list<auto> l = (1, "a");
    weak := l;
    return l;
}

hash<auto> sub get_hash() {
    hash<auto> h = {"a": 1, "z": "x"};
    weak := h;
    return h;
}

sub var_1() {
    list<auto> src = (1, "a");
    auto w := src;
    auto x;
    auto r = ((x += src), (src += 2));
    printf("auto += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_2() {
    list<auto> src = (1, "a");
    auto w := src;
    auto x;
    try {
        auto r = ((x += src), (src += 2));
        printf("auto += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_3() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto x;
    auto r = ((x += src), (src += {"b": 5}));
    printf("auto += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_4() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto x;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("auto += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_5() {
    auto x;
    auto r = (x += get_list());
    x[0] = 9;
    printf("auto += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_6() {
    auto x;
    auto r = (x += get_hash());
    x.a = 9;
    printf("auto += hash temporary: %y %y %y\n", weak, x, r);
}

sub var_7() {
    list<auto> src = (1, "a");
    auto w := src;
    auto x = NULL;
    auto r = ((x += src), (src += 2));
    printf("auto = NULL += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_8() {
    list<auto> src = (1, "a");
    auto w := src;
    auto x = NULL;
    try {
        auto r = ((x += src), (src += 2));
        printf("auto = NULL += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_9() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto x = NULL;
    auto r = ((x += src), (src += {"b": 5}));
    printf("auto = NULL += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_10() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto x = NULL;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("auto = NULL += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_11() {
    auto x = NULL;
    auto r = (x += get_list());
    x[0] = 9;
    printf("auto = NULL += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_12() {
    auto x = NULL;
    auto r = (x += get_hash());
    x.a = 9;
    printf("auto = NULL += hash temporary: %y %y %y\n", weak, x, r);
}

sub var_13() {
    list<auto> src = (1, "a");
    auto w := src;
    any x;
    auto r = ((x += src), (src += 2));
    printf("any += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_14() {
    list<auto> src = (1, "a");
    auto w := src;
    any x;
    try {
        auto r = ((x += src), (src += 2));
        printf("any += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_15() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    any x;
    auto r = ((x += src), (src += {"b": 5}));
    printf("any += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_16() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    any x;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("any += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_17() {
    any x;
    auto r = (x += get_list());
    x[0] = 9;
    printf("any += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_18() {
    any x;
    auto r = (x += get_hash());
    x.a = 9;
    printf("any += hash temporary: %y %y %y\n", weak, x, r);
}

sub var_19() {
    list<auto> src = (1, "a");
    auto w := src;
    any x = NULL;
    auto r = ((x += src), (src += 2));
    printf("any = NULL += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_20() {
    list<auto> src = (1, "a");
    auto w := src;
    any x = NULL;
    try {
        auto r = ((x += src), (src += 2));
        printf("any = NULL += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_21() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    any x = NULL;
    auto r = ((x += src), (src += {"b": 5}));
    printf("any = NULL += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_22() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    any x = NULL;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("any = NULL += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_23() {
    any x = NULL;
    auto r = (x += get_list());
    x[0] = 9;
    printf("any = NULL += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_24() {
    any x = NULL;
    auto r = (x += get_hash());
    x.a = 9;
    printf("any = NULL += hash temporary: %y %y %y\n", weak, x, r);
}

sub var_25() {
    list<auto> src = (1, "a");
    auto w := src;
    auto! x;
    auto r = ((x += src), (src += 2));
    printf("auto! += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_26() {
    list<auto> src = (1, "a");
    auto w := src;
    auto! x;
    try {
        auto r = ((x += src), (src += 2));
        printf("auto! += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_27() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto! x;
    auto r = ((x += src), (src += {"b": 5}));
    printf("auto! += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_28() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto! x;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("auto! += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_29() {
    auto! x;
    auto r = (x += get_list());
    x[0] = 9;
    printf("auto! += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_30() {
    auto! x;
    auto r = (x += get_hash());
    x.a = 9;
    printf("auto! += hash temporary: %y %y %y\n", weak, x, r);
}

sub var_31() {
    list<auto> src = (1, "a");
    auto w := src;
    auto! x = NULL;
    auto r = ((x += src), (src += 2));
    printf("auto! = NULL += list variable: %y %y %y %y\n", w, src, x, r);
}

sub var_32() {
    list<auto> src = (1, "a");
    auto w := src;
    auto! x = NULL;
    try {
        auto r = ((x += src), (src += 2));
        printf("auto! = NULL += list variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub var_33() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto! x = NULL;
    auto r = ((x += src), (src += {"b": 5}));
    printf("auto! = NULL += hash variable: %y %y %y %y\n", w, src, x, r);
}

sub var_34() {
    hash<auto> src = {"a": 1, "z": "x"};
    auto w := src;
    auto! x = NULL;
    try {
        auto r = ((x += src), (src += {"b": 5}));
        printf("auto! = NULL += hash variable in try: %y %y %y %y\n", w, src, x, r);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

sub temp_35() {
    auto! x = NULL;
    auto r = (x += get_list());
    x[0] = 9;
    printf("auto! = NULL += list temporary: %y %y %y\n", weak, x, r);
}

sub temp_36() {
    auto! x = NULL;
    auto r = (x += get_hash());
    x.a = 9;
    printf("auto! = NULL += hash temporary: %y %y %y\n", weak, x, r);
}

sub own_1() {
    auto x = (1, "a");
    auto w := x;
    auto r = (x += 2);
    x[0] = 9;
    printf("auto holds (1, 'a'), += 2: %y %y %y\n", w, x, r);
}

sub own_2() {
    auto x = (1, "a");
    auto w := x;
    auto r = (x += "b");
    x[0] = 9;
    printf("auto holds (1, 'a'), += 'b': %y %y %y\n", w, x, r);
}

sub own_3() {
    auto x = {"a": 1, "z": "x"};
    auto w := x;
    auto r = (x += {"b": 5});
    x.a = 9;
    printf("auto holds {'a': 1, 'z': 'x'}, += {'b': 5}: %y %y %y\n", w, x, r);
}

sub own_4() {
    auto x = "ab";
    auto w = x;
    auto r = (x += "c");
    x += "d";
    printf("auto holds 'ab', += 'c': %y %y %y\n", w, x, r);
}

sub own_5() {
    auto x = NULL;
    auto w = x;
    auto r = (x += 2);
    x += 1;
    printf("auto holds NULL, += 2: %y %y %y\n", w, x, r);
}

sub own_6() {
    auto x = NOTHING;
    auto w = x;
    auto r = (x += "b");
    x += "c";
    printf("auto holds NOTHING, += 'b': %y %y %y\n", w, x, r);
}

sub own_7() {
    any x = (1, "a");
    auto w := x;
    auto r = (x += 2);
    x[0] = 9;
    printf("any holds (1, 'a'), += 2: %y %y %y\n", w, x, r);
}

sub own_8() {
    any x = (1, "a");
    auto w := x;
    auto r = (x += "b");
    x[0] = 9;
    printf("any holds (1, 'a'), += 'b': %y %y %y\n", w, x, r);
}

sub own_9() {
    any x = {"a": 1, "z": "x"};
    auto w := x;
    auto r = (x += {"b": 5});
    x.a = 9;
    printf("any holds {'a': 1, 'z': 'x'}, += {'b': 5}: %y %y %y\n", w, x, r);
}

sub own_10() {
    any x = "ab";
    auto w = x;
    auto r = (x += "c");
    x += "d";
    printf("any holds 'ab', += 'c': %y %y %y\n", w, x, r);
}

sub own_11() {
    any x = NULL;
    auto w = x;
    auto r = (x += 2);
    x += 1;
    printf("any holds NULL, += 2: %y %y %y\n", w, x, r);
}

sub own_12() {
    any x = NOTHING;
    auto w = x;
    auto r = (x += "b");
    x += "c";
    printf("any holds NOTHING, += 'b': %y %y %y\n", w, x, r);
}

sub own_13() {
    auto! x = (1, "a");
    auto w := x;
    auto r = (x += 2);
    x[0] = 9;
    printf("auto! holds (1, 'a'), += 2: %y %y %y\n", w, x, r);
}

sub own_14() {
    auto! x = (1, "a");
    auto w := x;
    auto r = (x += "b");
    x[0] = 9;
    printf("auto! holds (1, 'a'), += 'b': %y %y %y\n", w, x, r);
}

sub own_15() {
    auto! x = {"a": 1, "z": "x"};
    auto w := x;
    auto r = (x += {"b": 5});
    x.a = 9;
    printf("auto! holds {'a': 1, 'z': 'x'}, += {'b': 5}: %y %y %y\n", w, x, r);
}

sub own_16() {
    auto! x = "ab";
    auto w = x;
    auto r = (x += "c");
    x += "d";
    printf("auto! holds 'ab', += 'c': %y %y %y\n", w, x, r);
}

sub own_17() {
    auto! x = NULL;
    auto w = x;
    auto r = (x += 2);
    x += 1;
    printf("auto! holds NULL, += 2: %y %y %y\n", w, x, r);
}

sub own_18() {
    auto! x = NOTHING;
    auto w = x;
    auto r = (x += "b");
    x += "c";
    printf("auto! holds NOTHING, += 'b': %y %y %y\n", w, x, r);
}

var_1();
var_2();
var_3();
var_4();
temp_5();
temp_6();
var_7();
var_8();
var_9();
var_10();
temp_11();
temp_12();
var_13();
var_14();
var_15();
var_16();
temp_17();
temp_18();
var_19();
var_20();
var_21();
var_22();
temp_23();
temp_24();
var_25();
var_26();
var_27();
var_28();
temp_29();
temp_30();
var_31();
var_32();
var_33();
var_34();
temp_35();
temp_36();
own_1();
own_2();
own_3();
own_4();
own_5();
own_6();
own_7();
own_8();
own_9();
own_10();
own_11();
own_12();
own_13();
own_14();
own_15();
own_16();
own_17();
own_18();
