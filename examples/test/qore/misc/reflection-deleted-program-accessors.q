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
        int meth() { return 1; }
    }
    public namespace M {}
    public enum E { A = 1 }
    public hashdecl H { int a; }
}
";

Program p(PO_NEW_STYLE);
p.parse(Src, "p");

# a Program that lives on, with an enum of its own
Program other(PO_NEW_STYLE);
other.parse("public enum OE { B = 2 }", "other");

GlobalVar gv = GlobalVar::forName(p, "N::g");
Constant c = Constant::forName(p, "N::C");
Namespace n = Namespace::forName(p, "N");
Class k = Class::forName(p, "N::K");
AbstractClassMember km = k.getMember("m");
ClassConstant kc = k.getConstant("KC");
AbstractMethod am = k.getMethod("meth");
AbstractMethodVariant amv = am.getVariants()[0];
Enum e = Enum::forName(p, "N::E");
Enum e2 = Enum::forName(p, "N::E");
Enum oe = Enum::forName(other, "OE");
TypedHash th = TypedHash::forName(p, "N::H");

#! the cases: each one calls an accessor that uses a namespace, class or symbol of the reflection object's Program
/** Only the accessor is called: an exception after the Program is deleted comes from it, not from a method of what
    it returns
*/
hash<string, code> cases = {
    "GlobalVar::getNamespace()": auto sub () { return gv.getNamespace(); },
    "Constant::getNamespace()": auto sub () { return c.getNamespace(); },
    "Enum::getNamespace()": auto sub () { return e.getNamespace(); },
    "TypedHash::getNamespace()": auto sub () { return th.getNamespace(); },
    "Namespace::getConstant()": auto sub () { return n.getConstant("C"); },
    "Namespace::getNamespace()": auto sub () { return n.getNamespace("M"); },
    "Namespace::getClass()": auto sub () { return n.getClass("K"); },
    "Namespace::getGlobalVar()": auto sub () { return n.getGlobalVar("g"); },
    "Namespace::getTypedHash()": auto sub () { return n.getTypedHash("H"); },
    "Namespace::getEnum()": auto sub () { return n.getEnum("E"); },
    "Class::getConstant()": auto sub () { return k.getConstant("KC"); },
    "Class::tryGetConstant()": auto sub () { return k.tryGetConstant("KC"); },
    "AbstractClassMember::getClass()": auto sub () { return km.getClass(); },
    "ClassConstant::getClass()": auto sub () { return kc.getClass(); },
    "AbstractMethod::getClass()": auto sub () { return am.getClass(); },
    "AbstractMethodVariant::getClass()": auto sub () { return amv.getClass(); },
    "AbstractMethodVariant::getMethod()": auto sub () { return amv.getMethod(); },
    "Enum::isEqual()": auto sub () { return e.isEqual(e2); },
    # the enum of the Program that lives on, compared with the enum of the deleted Program, both ways
    "Enum::isEqual() with another Program's enum": auto sub () { return e.isEqual(oe); },
    "Enum::isEqual() of another Program's enum": auto sub () { return oe.isEqual(e); },
};

#! runs the cases: before the deletion, the name of what each accessor returns is printed; after it, only whether it
#! returned
sub run_cases(bool deleted) {
    string label = deleted ? "after" : "before";
    foreach hash<auto> i in (cases.pairIterator()) {
        try {
            auto rv = i.value();
            printf("%s %s: %s\n", label, i.key, deleted ? "returned" : sprintf("%y", rv.typeCode() == NT_OBJECT
                ? rv.getName() : rv));
        } catch (hash<ExceptionInfo> ex) {
            printf("%s %s: %s%s\n", label, i.key, ex.err, ex.desc =~ /has already been deleted/ ? ""
                : " (" + ex.desc + ")");
        }
    }
}

# the accessors work while the Program exists
run_cases(False);
# its namespaces, classes and symbols are freed with it; the accessors raise PROGRAM-ERROR (issue #8836)
delete p;
run_cases(True);
printf("done\n");
