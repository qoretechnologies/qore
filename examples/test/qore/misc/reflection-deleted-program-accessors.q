#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# driver of reflection-deleted-program-accessors.qtest: prints the result of each case on a line of its own

%modern
%requires reflection

# the declarations of the Program that is deleted
const Src = "
public namespace N {
    public our int g;
    public const C = 1;
    public class K {
        public const KC = 2;
        public { int m; }
    }
    public namespace M {}
    public enum E { A = 1 }
    public hashdecl H { int a; }
}
";

Program p(PO_NEW_STYLE);
p.parse(Src, "p");

GlobalVar gv = GlobalVar::forName(p, "N::g");
Constant c = Constant::forName(p, "N::C");
Namespace n = Namespace::forName(p, "N");
Class k = Class::forName(p, "N::K");
AbstractClassMember km = k.getMember("m");
ClassConstant kc = k.getConstant("KC");
Enum e = Enum::forName(p, "N::E");
Enum e2 = Enum::forName(p, "N::E");
TypedHash th = TypedHash::forName(p, "N::H");

#! the cases: each one uses a namespace, class or symbol of the reflection object's Program
hash<string, code> cases = {
    "GlobalVar::getNamespace()": auto sub () { return gv.getNamespace().getName(); },
    "Constant::getNamespace()": auto sub () { return c.getNamespace().getName(); },
    "Enum::getNamespace()": auto sub () { return e.getNamespace().getName(); },
    "TypedHash::getNamespace()": auto sub () { return th.getNamespace().getName(); },
    "Namespace::getConstant()": auto sub () { return n.getConstant("C").getName(); },
    "Namespace::getNamespace()": auto sub () { return n.getNamespace("M").getName(); },
    "Namespace::getClass()": auto sub () { return n.getClass("K").getName(); },
    "Namespace::getGlobalVar()": auto sub () { return n.getGlobalVar("g").getName(); },
    "Namespace::getTypedHash()": auto sub () { return n.getTypedHash("H").getName(); },
    "Namespace::getEnum()": auto sub () { return n.getEnum("E").getName(); },
    "Class::getConstant()": auto sub () { return k.getConstant("KC").getName(); },
    "Class::tryGetConstant()": auto sub () { return k.tryGetConstant("KC").getName(); },
    "AbstractClassMember::getClass()": auto sub () { return km.getClass().getName(); },
    "ClassConstant::getClass()": auto sub () { return kc.getClass().getName(); },
    "Enum::isEqual()": auto sub () { return e.isEqual(e2); },
};

sub run_cases(string label) {
    foreach hash<auto> i in (cases.pairIterator()) {
        try {
            printf("%s %s: %y\n", label, i.key, i.value());
        } catch (hash<ExceptionInfo> ex) {
            printf("%s %s: %s%s\n", label, i.key, ex.err, ex.desc =~ /has already been deleted/ ? ""
                : " (" + ex.desc + ")");
        }
    }
}

# the accessors work while the Program exists
run_cases("before");
# its namespaces, classes and symbols are freed with it; the accessors raise PROGRAM-ERROR (issue #8836)
delete p;
run_cases("after");
printf("done\n");
