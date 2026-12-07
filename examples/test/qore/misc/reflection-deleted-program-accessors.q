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
        public {
            int m = 1;
            static int sm = 3;
        }
        int meth() { return 1; }
    }
    public namespace M {}
    public enum E { A = 1 }
    # a class without objects: its members are freed with the Program
    public class K2 {
        public {
            int n = 1;
        }
    }
    public hashdecl H { int a; }
    public sub fn(int a) {}
}

# returns a closure of this Program, which reads a value with a reflection object while the thread is in the Program
public code sub get_reader() {
    return auto sub (object r) { return r.getValue(); };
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
Function fn = Function::forName(p, "N::fn");
StaticMember ksm = k.getStaticMember("sm");
NormalMember knm = k.getNormalMember("m");
Class k2 = Class::forName(p, "N::K2");
NormalMember knm2 = k2.getNormalMember("n");
object ko = k.newObject();
code reader = p.callFunction("get_reader");
# the global variable's value, which GlobalVar::getValue() returns
p.setGlobalVarValue("N::g", 5);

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
    # the value accessors hold the Program before their checks, which decide in the calling code's context, and then
    # enter it (issue #8856)
    "GlobalVar::getValue()": auto sub () { return gv.getValue(); },
    "GlobalVar::setValue()": auto sub () { return gv.setValue(6); },
    "Constant::getValue()": auto sub () { return c.getValue(); },
    "StaticMember::getValue()": auto sub () { return ksm.getValue(); },
    "StaticMember::setValue()": auto sub () { return ksm.setValue(4); },
    "NormalMember::getValue()": auto sub () { return knm.getValue(ko); },
    "NormalMember::setValue()": auto sub () { return knm.setValue(ko, 2); },
    # the member of a class without objects, with an object of another class
    "NormalMember::getValue() of a class without objects": auto sub () { return knm2.getValue(ko); },
    # the defaults of members, whose checks read the class and the member (issue #8856)
    "AbstractMember::getDefaultValue()": auto sub () { return knm.getDefaultValue(); },
    "AbstractMember::getDefaultValue() of a static member": auto sub () { return ksm.getDefaultValue(); },
    "AbstractMember::getDefaultValue() of a class without objects": auto sub () { return knm2.getDefaultValue(); },
    # the variants of a function, whose export check reads the function (issue #8836)
    "Function::getVariants()": auto sub () { return fn.getVariants().size(); },
    "Function::getVariant()": auto sub () { return fn.getVariant(IntType); },
    "Function::getVariantArgs()": auto sub () { return fn.getVariantArgs(IntType); },
    # the casts of a typed hash, whose checks read the typed hash and its namespace (issue #8836)
    "TypedHash::doCast()": auto sub () { return th.doCast({"a": 1}); },
    "TypedHash::doCastWithOverrides()": auto sub () { return th.doCastWithOverrides({"a": 1}, {"a": 2}); },
    "TypedHash::doCastValues()": auto sub () { return th.doCastValues({"x": {"a": 1}}); },
    "TypedHash::doCastValuesWithOverrides()": auto sub () {
        return th.doCastValuesWithOverrides({"x": {"a": 1}}, {"x": {"a": 2}});
    },
    # the serialization of a class handle, which reads the class's path (of a class without objects, which is freed
    # with the Program), and of a typed hash handle (issue #8836)
    "Class serialization of a class without objects": auto sub () { return k2.serialize().size() > 0; },
    "TypedHash serialization": auto sub () { return th.serialize().size() > 0; },
    # a value read while the thread is in the Program already, by its own code (the hold that the thread needs no
    # longer; after the deletion, the call of the Program's closure is refused before the accessor runs)
    "GlobalVar::getValue() in the Program": auto sub () { return reader(gv); },
};

#! runs the cases: before the deletion, the name of what each accessor returns is printed; after it, only whether it
#! returned
sub run_cases(bool deleted) {
    string label = deleted ? "after" : "before";
    foreach hash<auto> i in (cases.pairIterator()) {
        try {
            auto rv = i.value();
            # an object is printed by its name, or by its class if it has none (a variant)
            printf("%s %s: %s\n", label, i.key, deleted ? "returned" : sprintf("%y", rv.typeCode() == NT_OBJECT
                ? (rv.hasCallableMethod("getName") ? rv.getName() : rv.className()) : rv));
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

# the Program that the thread deletes while a value accessor holds it, and a static member of it
our *Program tp;
our *StaticMember hw;
# the events of delete_during_hold(), in their order
our list<string> events = ();

#! records the value of Holder::w, or the exception that reading it raises
sub record_w(string when) {
    try {
        events += sprintf("%s: Holder::w = %y", when, hw.getValue());
    } catch (hash<ExceptionInfo> ex) {
        events += sprintf("%s: Holder::w: %s", when, ex.err);
    }
}

#! the thread deletes the Program while StaticMember::setValue() holds it: the old value's destructor deletes it,
#! while the thread is in the Program, so the Program's data stays valid until the thread leaves it and releases it;
#! the deletion is completed then, before setValue() returns
sub delete_during_hold() {
    tp = new Program(PO_NEW_STYLE);
    tp.parse("
public class Holder {
    public {
        static auto v;
        static int w = 7;
    }
}
# its destructor, which runs when Holder::v is set, calls the code that deletes the Program
public class Victim {
    public {
        static *code del;
    }
    destructor() {
        Victim::del();
    }
}
public sub init(code del) {
    Victim::del = del;
    Holder::v = new Victim();
}
", "tp");
    tp.callFunction("init", sub () {
            delete tp;
            record_w("deleted in the destructor");
        });
    Class holder = Class::forName(tp, "Holder");
    StaticMember hv = holder.getStaticMember("v");
    hw = holder.getStaticMember("w");
    try {
        hv.setValue(1);
        events += "setValue() returned";
    } catch (hash<ExceptionInfo> ex) {
        events += sprintf("setValue(): %s: %s", ex.err, ex.desc);
    }
    record_w("after setValue()");
    map printf("delete during hold: %s\n", $1), events;
}
delete_during_hold();
printf("done\n");
