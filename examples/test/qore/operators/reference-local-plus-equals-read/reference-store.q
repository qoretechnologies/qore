#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern
%enable-debug

# the program of reference-local-plus-equals-read.qtest for stores to a local that holds a reference which another
# function assigned: the value is assigned to the variable that the reference designates, with the check of its type,
# and the local keeps the reference (qore#9670)

our string str_target = "t";
our int int_target = 3;
our float float_target = 2.5;
our bool bool_target = False;
int source = 4;

auto sub get(int i) {
    switch (i) {
        case 0: return 7;
        case 1: return 1.5;
        case 2: return True;
        case 3: return "x";
        case 4: return NOTHING;
        case 5: return 2026-01-01Z;
    }
}

sub show(string title) {
    printf("%s: %y %y %y %y\n", title, str_target, int_target, float_target, bool_target);
    str_target = "t";
    int_target = 3;
    float_target = 2.5;
    bool_target = False;
}

sub typed(reference<int> r) {
    int i = 2;
    r += i;
    r += 1;
    ++r;
    r = i + r;
}

# in a function, as a reference made in the top-level code would keep the interpreter from storing to its locals
# directly
sub call_typed() {
    typed(\int_target);
}

any any_str;

sub set_any_str() {
    any_str = \str_target;
}

any any_int;

sub set_any_int() {
    any_int = \int_target;
}

any any_float;

sub set_any_float() {
    any_float = \float_target;
}

any any_bool;

sub set_any_bool() {
    any_bool = \bool_target;
}

auto auto_str;

sub set_auto_str() {
    auto_str = \str_target;
}

auto auto_int;

sub set_auto_int() {
    auto_int = \int_target;
}

auto auto_float;

sub set_auto_float() {
    auto_float = \float_target;
}

auto auto_bool;

sub set_auto_bool() {
    auto_bool = \bool_target;
}

set_any_str();
try {
    any_str = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str int");
try {
    any_str = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str float");
try {
    any_str = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str bool");
try {
    any_str = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str string");
try {
    any_str = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str no value");
try {
    any_str = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str expression");
try {
    any_str = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str comparison");
try {
    any_str = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str variable");
try {
    any r = (any_str = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str value used");
try {
    any_str += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str +=");
try {
    any_str += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str += variable");
try {
    any_str += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_str += string");
for (int i = 0; i < 6; ++i) {
    try {
        any_str = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("any_str call %d", i));
}

set_any_int();
try {
    any_int = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int int");
try {
    any_int = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int float");
try {
    any_int = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int bool");
try {
    any_int = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int string");
try {
    any_int = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int no value");
try {
    any_int = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int expression");
try {
    any_int = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int comparison");
try {
    any_int = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int variable");
try {
    any r = (any_int = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int value used");
try {
    any_int += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int +=");
try {
    any_int += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int += variable");
try {
    any_int += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_int += string");
for (int i = 0; i < 6; ++i) {
    try {
        any_int = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("any_int call %d", i));
}

set_any_float();
try {
    any_float = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float int");
try {
    any_float = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float float");
try {
    any_float = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float bool");
try {
    any_float = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float string");
try {
    any_float = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float no value");
try {
    any_float = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float expression");
try {
    any_float = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float comparison");
try {
    any_float = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float variable");
try {
    any r = (any_float = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float value used");
try {
    any_float += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float +=");
try {
    any_float += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float += variable");
try {
    any_float += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_float += string");
for (int i = 0; i < 6; ++i) {
    try {
        any_float = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("any_float call %d", i));
}

set_any_bool();
try {
    any_bool = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool int");
try {
    any_bool = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool float");
try {
    any_bool = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool bool");
try {
    any_bool = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool string");
try {
    any_bool = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool no value");
try {
    any_bool = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool expression");
try {
    any_bool = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool comparison");
try {
    any_bool = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool variable");
try {
    any r = (any_bool = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool value used");
try {
    any_bool += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool +=");
try {
    any_bool += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool += variable");
try {
    any_bool += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("any_bool += string");
for (int i = 0; i < 6; ++i) {
    try {
        any_bool = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("any_bool call %d", i));
}

set_auto_str();
try {
    auto_str = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str int");
try {
    auto_str = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str float");
try {
    auto_str = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str bool");
try {
    auto_str = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str string");
try {
    auto_str = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str no value");
try {
    auto_str = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str expression");
try {
    auto_str = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str comparison");
try {
    auto_str = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str variable");
try {
    any r = (auto_str = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str value used");
try {
    auto_str += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str +=");
try {
    auto_str += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str += variable");
try {
    auto_str += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_str += string");
for (int i = 0; i < 6; ++i) {
    try {
        auto_str = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("auto_str call %d", i));
}

set_auto_int();
try {
    auto_int = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int int");
try {
    auto_int = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int float");
try {
    auto_int = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int bool");
try {
    auto_int = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int string");
try {
    auto_int = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int no value");
try {
    auto_int = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int expression");
try {
    auto_int = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int comparison");
try {
    auto_int = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int variable");
try {
    any r = (auto_int = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int value used");
try {
    auto_int += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int +=");
try {
    auto_int += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int += variable");
try {
    auto_int += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_int += string");
for (int i = 0; i < 6; ++i) {
    try {
        auto_int = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("auto_int call %d", i));
}

set_auto_float();
try {
    auto_float = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float int");
try {
    auto_float = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float float");
try {
    auto_float = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float bool");
try {
    auto_float = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float string");
try {
    auto_float = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float no value");
try {
    auto_float = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float expression");
try {
    auto_float = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float comparison");
try {
    auto_float = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float variable");
try {
    any r = (auto_float = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float value used");
try {
    auto_float += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float +=");
try {
    auto_float += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float += variable");
try {
    auto_float += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_float += string");
for (int i = 0; i < 6; ++i) {
    try {
        auto_float = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("auto_float call %d", i));
}

set_auto_bool();
try {
    auto_bool = 7;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool int");
try {
    auto_bool = 1.5;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool float");
try {
    auto_bool = True;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool bool");
try {
    auto_bool = "x";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool string");
try {
    auto_bool = NOTHING;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool no value");
try {
    auto_bool = source + 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool expression");
try {
    auto_bool = source < 1;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool comparison");
try {
    auto_bool = source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool variable");
try {
    any r = (auto_bool = 9);
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool value used");
try {
    auto_bool += 4;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool +=");
try {
    auto_bool += source;
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool += variable");
try {
    auto_bool += "y";
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
show("auto_bool += string");
for (int i = 0; i < 6; ++i) {
    try {
        auto_bool = get(i);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    show(sprintf("auto_bool call %d", i));
}

call_typed();
show("typed");
