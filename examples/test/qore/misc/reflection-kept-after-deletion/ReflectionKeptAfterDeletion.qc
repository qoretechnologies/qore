# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

#! Reflection objects of a class and of its members, methods and variants are kept while their Program goes away
/** One thread: a Program declares a class, an object of the class is made, and the reflection objects of the
    running part are taken.  The object and then the Program are deleted while the reflection objects are kept.  Then
    isEqual(), which does not enter the Program (but for the class), gives its value, each listed method, which
    enters the Program, raises PROGRAM-ERROR, and the reflection objects are released at the end.  Part 1: the class,
    a normal member, a method and its variant; part 2: a constant and a static member of the Program's own class.
*/
class ReflectionKeptAfterDeletionBase inherits QUnit::Test {
    public {
        #! the class of the Program
        const Source = "
class C {
    public {
        int n = 1;
        static int s = 2;
        const K = 3;
    }
    int m(int x) { return x + n; }
}
object sub mk() { return new C(); }
";

        #! the methods of each reflection object that are called after the deletion; each enters the Program
        const Methods = {
            "class": ("getName", "getLanguage", "getModifiers", "getModifierList", "isBuiltin", "isUser",
                "isAbstract", "isInjected", "isModulePublic", "isPseudoClass", "getId", "getHash", "hasMemberGate",
                "hasMethodGate", "hasMemberNotification", "getDomain", "getDomainStringList", "getMethods",
                "getVariants", "getParentClasses", "getPathName", "getModuleName", "getTypeParameters",
                "getTypeParameterDefaults", "getTypeParameterBounds", "hasConstructorMethod", "hasDestructorMethod",
                "hasCopyMethod", "getDestructorVariant", "getCopyVariant", "getConstructorMethod",
                "getDestructorMethod", "getCopyMethod", "getNormalMethods", "getStaticMethods",
                "getAllNormalMethods", "getAllStaticMethods", "getAllMethods", "getNormalVariants",
                "getStaticVariants", "getConstructorVariants", "getIfDestructorVariant", "getIfCopyVariant",
                "getType", "getOrNothingType", "getClassHierarchy", "getMembers", "getConstants", "getNamespace"),
            "normal member": ("getName", "getType", "getDefaultValue", "getModifiers", "getModifierList",
                "getAccessModifierString", "isBuiltin", "isUser", "isStatic", "isTransient", "getClass"),
            "method": ("getName", "getModuleName", "isBuiltin", "isUser", "isInjected", "isMethod",
                "isPseudoMethod", "numVariants", "getCodeFlags", "getCodeFlagList", "getDomain",
                "getDomainStringList", "isStatic", "getMethodTypeName", "getVariants", "getClass"),
            "variant": ("getCodeFlags", "getCodeFlagList", "getDeprecationMessage", "getModifiers",
                "getModifierList", "getFunction", "getDomain", "getDomainStringList", "isBuiltin", "isUser",
                "isNamedCallable", "isInjected", "hasBody", "empty", "isMethodVariant", "isPseudoMethodVariant",
                "numParams", "getReturnTypeString", "getReturnType", "getParamTypes", "getParamNames",
                "getNamedParameterNames", "isAbstract", "isFinal", "isConstMethod", "getMethod", "getClass",
                "getAccessModifierString"),
            "constant": ("getName", "getModuleName", "getModifiers", "getModifierList", "isClassConstant",
                "isBuiltin", "isUser", "getType", "getValue", "getClass"),
            "static member": ("getName", "getType", "getDefaultValue", "getModifiers", "getModifierList",
                "getAccessModifierString", "isBuiltin", "isUser", "isStatic", "isTransient", "getClass",
                "getValue"),
        };
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "class, normal member, method and variant after the deletion of their Program",
            \testPart1());
        addPartCase(2, "constant and static member after the deletion of their Program", \testPart2());
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! part 1: the class, a normal member, a method and its variant
    testPart1() {
        testKept(("class", "normal member", "method", "variant"));
    }

    #! part 2: a constant and a static member of the Program's own class
    testPart2() {
        testKept(("constant", "static member"));
    }

    #! takes the reflection objects of \a kinds, deletes the object and the Program, and calls their methods
    testKept(list<string> kinds) {
        Program p(PO_NEW_STYLE);
        p.parse(Source, "kept-after-deletion");
        object o = p.callFunction("mk");

        # only the reflection objects of the kinds of this part are taken
        hash<string, object> refl = {};
        {
            Class cls = Class::forName(p, "C");
            foreach string kind in (kinds) {
                switch (kind) {
                    case "class": refl{kind} = cls; break;
                    case "normal member": refl{kind} = cls.getMember("n"); break;
                    case "method": refl{kind} = cls.getMethod("m"); break;
                    case "variant": refl{kind} = cls.getMethod("m").getVariants()[0]; break;
                    case "constant": refl{kind} = cls.getConstant("K"); break;
                    case "static member": refl{kind} = cls.getStaticMember("s"); break;
                }
            }
        }

        # the values before the deletion
        if (refl."class") {
            assertEq("C", refl."class".getName());
        }
        if (refl."normal member") {
            assertEq("n", refl."normal member".getName());
        }
        if (refl."method") {
            assertEq("normal", refl."method".getMethodTypeName());
        }
        if (refl."variant") {
            assertEq(1, refl."variant".numParams());
        }
        if (refl."constant") {
            assertEq(3, refl."constant".getValue());
        }
        if (refl."static member") {
            assertEq(2, refl."static member".getValue());
        }

        delete o;
        delete p;

        # isEqual() compares the declarations without entering the Program and gives its value; the class's
        # isEqual() enters the Program like the other methods of the class
        foreach string kind in (kinds) {
            if (kind == "class") {
                continue;
            }
            object r = refl{kind};
            assertTrue(r.isEqual(r), kind);
        }

        # each listed method enters the Program and raises PROGRAM-ERROR
        foreach string kind in (kinds) {
            object r = refl{kind};
            foreach string m in (Methods{kind}) {
                assertThrows("PROGRAM-ERROR", sub () { call_object_method(r, m); }, NOTHING,
                    sprintf("%s %s()", kind, m));
            }
        }

        # the reflection objects are released here, after their Program
        remove refl;
    }
}
