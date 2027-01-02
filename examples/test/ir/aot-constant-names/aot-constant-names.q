#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# prints the values of constants that have the names of builtin constants; run by aot-constant-names.qtest
# the constants of the script are read with their paths, and in a function, a method and an initializer by their names
# as well: the namespace of the code is searched first there

%modern

%requires ./AotConstantNames.qm

hashdecl Item {
    int y;
}

int sub value(int i) {
    return i;
}

list<hash<auto>> sub items(int y) {
    return ({"y": y},);
}

# the names of members of a builtin enum
const Second = value(1);
const Month = 2;
# the names of other builtin constants
const M_PI = value(3);
const PO_NEW_STYLE = value(4);
const NT_STRING = 5;
# no builtin constant has this name
const Alpha = value(6);
# a constant with a declared type, and constants that use the others
const list<hash<Item>> Minute = items(7);
const Sum = ::Second + ::Month + ::M_PI + ::PO_NEW_STYLE + ::NT_STRING + Alpha;
const hash<auto> Names = {"second": ::Second, "list": (::M_PI, ::NT_STRING), "minute": ::Minute};

# read without a path in an initializer
const NoPath = (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING);

# a function reference in a constant, called without a path
const NT_DATE = \value();

int sub call_no_path() {
    return NT_DATE(31);
}

# read without a path in a function
list<int> sub get_no_path() {
    return (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING);
}

# read without a path in a class that has no constants of these names
class NoPathReader {
    static list<int> getStatic() {
        return (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING);
    }

    list<int> get() {
        return (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING);
    }
}

namespace N1 {
    public const Month = value(11);
    public const M_PI = 12;
    public const Both = (N1::Month, N1::M_PI);

    # the namespace has no constant of the second name: the builtin one comes before the one of the script
    public list<auto> sub get_no_path() {
        return (Month, Second);
    }
}

# the constants of a class are found first in its code
class Constants {
    public {
        const Month = value(21);
        const M_PI = 22;
        const Own = (Month, M_PI);
    }

    static list<int> get() {
        return (Month, M_PI);
    }
}

sub main() {
    printf("enum members: %y, %y\n", ::Second, ::Month);
    printf("constants: %y, %y, %y\n", ::M_PI, ::PO_NEW_STYLE, ::NT_STRING);
    printf("no builtin: %y\n", Alpha);
    printf("declared type: %y, %s\n", ::Minute, ::Minute.fullType());
    printf("in constants: %y, %y\n", Sum, Names);
    printf("namespace: %y, %y, %y\n", N1::Month, N1::M_PI, N1::Both);
    printf("class: %y, %y, %y, %y\n", Constants::Month, Constants::M_PI, Constants::Own, Constants::get());
    printf("module: %y, %y, %y, %y\n", ::Hour, ::M_PIn, AotConstantNames::Day, AotConstantNames::get_module_values());
    printf("no path, initializer: %y\n", NoPath);
    printf("no path, function: %y\n", get_no_path());
    printf("no path, static method: %y\n", NoPathReader::getStatic());
    printf("no path, method: %y\n", new NoPathReader().get());
    printf("no path, declared type: %y, %s\n", Minute, Minute.fullType());
    printf("no path, namespace: %y, %y\n", N1::get_no_path()[0], N1::get_no_path()[1] == Qore::DateUnit::Second);
    printf("no path, module: %y\n", get_root_module_values());
    # the builtin constants, by their paths and, for names that the script does not declare, without them
    printf("builtin: %y, %y, %y\n", Qore::DateUnit::Second == cast<DateUnit>("second"), Qore::M_PI > 3.14
        && Qore::M_PI < 3.15, Qore::NT_STRING == "".typeCode());
    printf("builtin, no path: %y, %y\n", NT_INT == 1.typeCode(), NT_FLOAT == 1.0.typeCode());
}

main();
printf("no path, top level: %y\n", (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING));
code top = list<int> sub () { return (Second, Month, M_PI, PO_NEW_STYLE, NT_STRING); };
printf("no path, closure: %y\n", top());
printf("no path, calls: %y, %y\n", call_no_path(), NT_DATE(32));
