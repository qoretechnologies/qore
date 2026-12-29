#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references
%requires EnumStringKeyModule

const Keys = {
    KeyName::One: 1,
    KeyName::Six: 6,
    KeyName::Seven: 7,
};

#! constants of this script, defined by the module's enumeration and by its constants
const LocalSix = KeyName::Six;
const LocalOne = EnumOne;

const ConstantKeys = {
    PlainEmpty: 1,
    PlainShort: 2,
    PlainSix: 3,
    PlainLong: 4,
};

const EnumConstantKeys = {
    EnumEmpty: 1,
    EnumOne: 2,
    EnumSix: 3,
    EnumLong: 4,
};

hash<auto> sub constants(int i) {
    return {
        PlainShort: i,
        PlainSix: i + 1,
        LocalOne: i + 2,
        LocalSix: i + 3,
        EnumLong: i + 4,
    };
}

hash<auto> sub literal(int i) {
    return {
        KeyName::Empty: i,
        KeyName::One: i + 1,
        KeyName::Two: i + 2,
        KeyName::Six: i + 6,
        KeyName::Seven: i + 7,
        KeyName::Umlaut: i + 8,
        KeyName::Long: i + 9,
        KeyNumber::One: i + 10,
    };
}

string sub steps(KeyHolder top, KeyHolder other) {
    top.(KeyName::One).(KeyName::Six) := other;
    top.(EnumLong).(LocalOne) := other;
    return top.a.sixsix.name + " " + top.seven77.a.name;
}

# a weak reference to the hash in a member designates that of the member, also if the hash was shared before
string sub sources(KeyHolder top) {
    hash<auto> shared = {"k": 1};
    top.bc = shared;
    top.a.bc = shared;
    auto direct := top.(KeyName::Two);
    auto path := top.(LocalOne).(KeyName::Two);
    top.bc.k = 2;
    top.a.bc.k = 3;
    return sprintf("%d %d %d", shared.k, direct.k, path.k);
}

for (int i = 0; i < 3; ++i) {
    printf("%y\n", literal(i));
}
printf("%y\n%y\n%y\n%y\n", Keys, ConstantKeys, EnumConstantKeys, constants(5));
KeyHolder top("top");
top.a = new KeyHolder("first");
top.seven77 = new KeyHolder("second");
KeyHolder other("other");
printf("%s\n%s\n", sources(top), steps(top, other));
