/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

// Verifies that C++ method-pointer invocation entry points (QoreObject::evalMethod, QoreObject::evalMethodVariant,
// QoreObject::evalStaticMethod, QoreObject::evalStaticMethodVariant, QoreMethod::execManaged, and
// QoreExternalMethodFunction::evalNormalMethod) refuse constructor, destructor, and copy methods with
// ILLEGAL-EXPLICIT-METHOD-CALL instead of invoking the wrong virtual method via type confusion.

#include <qore/Qore.h>
#include <qore/QoreReflection.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int fail(const char* what) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    return 1;
}

static bool expect_err(ExceptionSink& xsink, const char* expected_err, const char* label) {
    if (!xsink) {
        std::fprintf(stderr, "FAIL: %s: expected %s, got no exception\n", label, expected_err);
        return false;
    }
    QoreStringValueHelper err(xsink.getExceptionErr());
    bool ok = std::strcmp(err->c_str(), expected_err) == 0;
    if (!ok) {
        QoreStringValueHelper desc(xsink.getExceptionDesc());
        std::fprintf(stderr, "FAIL: %s: expected %s, got %s: %s\n", label, expected_err, err->c_str(), desc->c_str());
    }
    xsink.clear();
    return ok;
}

int main(int argc, char** argv) {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int rc = 0;

    {
        ExceptionSink xsink;
        QoreProgram* pgm = new QoreProgram(PO_MODERN);
        pgm->parse(
            "%modern\n"
            "class Base {\n"
            "    public { int b = 1; }\n"
            "    constructor(int v = 10) { b = v; }\n"
            "}\n"
            "class V inherits Base {\n"
            "    public { int n = 0; int runs = 0; }\n"
            "    constructor() : Base(7) { ++runs; n = 42; }\n"
            "    destructor() {}\n"
            "    copy() { n = 99; }\n"
            "    int getN() { return n; }\n"
            "    int getOther() { return n + 1; }\n"
            "    auto memberGate(string k) { return 'mg:' + k; }\n"
            "    static int sfn() { return 123; }\n"
            "}\n"
            "class Other { constructor() {} }\n"
            "int sub fn_a() { return 10; }\n"
            "int sub fn_b() { return 20; }\n"
            "V sub make_v() { return new V(); }\n"
            "Program sub make_imported_pgm() { Program p(PO_MODERN); p.importClass(\"V\"); return p; }\n"
            "Counter sub make_counter() { return new Counter(5); }\n"
            "Mutex sub make_mutex() { return new Mutex(); }\n",
            "special-methods-cpp", &xsink, &xsink, 0);
        if (xsink) {
            xsink.handleExceptions();
            pgm->deref(&xsink);
            qore_cleanup();
            return fail("parse failed");
        }

        const QoreClass* vcls = pgm->findClass("V", &xsink);
        const QoreClass* ctrcls = pgm->findClass("Counter", &xsink);
        const QoreClass* mtxcls = pgm->findClass("Mutex", &xsink);
        if (!vcls || !ctrcls || !mtxcls || xsink) {
            xsink.handleExceptions();
            pgm->deref(&xsink);
            qore_cleanup();
            return fail("findClass failed");
        }

        const QoreMethod* ctor = vcls->findLocalMethod("constructor");
        const QoreMethod* dtor = vcls->findLocalMethod("destructor");
        const QoreMethod* copy = vcls->findLocalMethod("copy");
        const QoreMethod* normal = vcls->findLocalMethod("getN");
        const QoreMethod* other_normal = vcls->findLocalMethod("getOther");
        const QoreMethod* mg = vcls->findLocalMethod("memberGate");
        const QoreMethod* sm = vcls->findLocalStaticMethod("sfn");
        const QoreClass* other_cls = pgm->findClass("Other", &xsink);
        const QoreMethod* other_ctor = other_cls ? other_cls->findLocalMethod("constructor") : nullptr;
        const QoreExternalFunction* fn_a = pgm->findFunction("fn_a");
        const QoreExternalFunction* fn_b = pgm->findFunction("fn_b");
        if (!ctor || !dtor || !copy || !normal || !other_normal || !mg || !sm || !other_ctor || !fn_a || !fn_b) {
            pgm->deref(&xsink);
            qore_cleanup();
            return fail("findLocalMethod/findFunction failed");
        }

        const QoreExternalMethodVariant* ctor_v =
            static_cast<const QoreExternalMethodVariant*>(ctor->getFunction()->getFirstVariant());
        const QoreExternalMethodVariant* dtor_v =
            static_cast<const QoreExternalMethodVariant*>(dtor->getFunction()->getFirstVariant());
        const QoreExternalMethodVariant* copy_v =
            static_cast<const QoreExternalMethodVariant*>(copy->getFunction()->getFirstVariant());
        const QoreExternalMethodVariant* normal_v =
            static_cast<const QoreExternalMethodVariant*>(normal->getFunction()->getFirstVariant());
        const QoreExternalMethodVariant* other_normal_v =
            static_cast<const QoreExternalMethodVariant*>(other_normal->getFunction()->getFirstVariant());
        const QoreExternalMethodVariant* other_ctor_v =
            static_cast<const QoreExternalMethodVariant*>(other_ctor->getFunction()->getFirstVariant());
        const QoreExternalVariant* fn_b_v = fn_b->getFirstVariant();

        {
            ValueHolder vh(pgm->callFunction("make_v", nullptr, &xsink), &xsink);
            ValueHolder ctrh(pgm->callFunction("make_counter", nullptr, &xsink), &xsink);
            ValueHolder mtxh(pgm->callFunction("make_mutex", nullptr, &xsink), &xsink);
            if (xsink || vh->getType() != NT_OBJECT || ctrh->getType() != NT_OBJECT || mtxh->getType() != NT_OBJECT) {
                xsink.handleExceptions();
                pgm->deref(&xsink);
                qore_cleanup();
                return fail("object creation failed");
            }

        QoreObject* vobj = vh->get<QoreObject>();
        QoreObject* ctrobj = ctrh->get<QoreObject>();
        QoreObject* mtxobj = mtxh->get<QoreObject>();

        // 1. QoreObject::evalMethod(const QoreMethod&, ...) — both overloads
        vobj->evalMethod(*ctor, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(ctor)")) rc = 1;
        vobj->evalMethod(*dtor, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(dtor)")) rc = 1;
        vobj->evalMethod(*copy, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(copy)")) rc = 1;

        vobj->evalMethod(*ctor, vcls, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(ctor, cls)")) rc = 1;
        vobj->evalMethod(*dtor, vcls, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(dtor, cls)")) rc = 1;
        vobj->evalMethod(*copy, vcls, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethod(copy, cls)")) rc = 1;

        // 2. QoreObject::evalMethodVariant — both overloads + mismatched variant
        vobj->evalMethodVariant(*ctor, ctor_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethodVariant(ctor)")) rc = 1;
        vobj->evalMethodVariant(*dtor, dtor_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethodVariant(dtor)")) rc = 1;
        vobj->evalMethodVariant(*copy, copy_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethodVariant(copy)")) rc = 1;
        vobj->evalMethodVariant(*normal, dtor_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalMethodVariant(normal, dtor_v)")) rc = 1;
        vobj->evalMethodVariant(*normal,
            reinterpret_cast<const QoreExternalMethodVariant*>(fn_a->getFirstVariant()), nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalMethodVariant(normal, non_method_fn_v)")) rc = 1;

        vobj->evalMethodVariant(*dtor, vcls, dtor_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalMethodVariant(dtor, cls)")) rc = 1;

        // 3. QoreObject::evalStaticMethod / evalStaticMethodVariant
        QoreObject::evalStaticMethod(*dtor, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalStaticMethod(dtor)")) rc = 1;
        QoreObject::evalStaticMethod(*ctor, vcls, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalStaticMethod(ctor, cls)")) rc = 1;
        QoreObject::evalStaticMethod(*normal, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethod(normal)")) rc = 1;
        QoreObject::evalStaticMethodVariant(*dtor, dtor_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "evalStaticMethodVariant(dtor)")) rc = 1;
        QoreObject::evalStaticMethodVariant(*normal, normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethodVariant(normal)")) rc = 1;

        // 4. QoreMethod::execManaged
        ctor->execManaged(vobj, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "execManaged(ctor)")) rc = 1;
        dtor->execManaged(vobj, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "execManaged(dtor)")) rc = 1;
        copy->execManaged(vobj, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "execManaged(copy)")) rc = 1;

        // 5. QoreExternalMethodFunction::evalNormalMethod
        static_cast<const QoreExternalMethodFunction*>(ctor->getFunction())
            ->evalNormalMethod(vobj, nullptr, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "QEMF::evalNormalMethod(ctor)")) rc = 1;
        static_cast<const QoreExternalMethodFunction*>(dtor->getFunction())
            ->evalNormalMethod(vobj, dtor_v, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "QEMF::evalNormalMethod(dtor_v)")) rc = 1;
        static_cast<const QoreExternalMethodFunction*>(copy->getFunction())
            ->evalNormalMethod(vobj, copy_v, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "QEMF::evalNormalMethod(copy_v)")) rc = 1;

        // 6. Builtin classes: Counter and Mutex special lifecycle methods
        const QoreMethod* ctr_ctor = ctrcls->findLocalMethod("constructor");
        const QoreMethod* ctr_dtor = ctrcls->findLocalMethod("destructor");
        const QoreMethod* mtx_dtor = mtxcls->findLocalMethod("destructor");
        const QoreMethod* mtx_copy = mtxcls->findLocalMethod("copy");
        if (ctr_ctor) {
            ctrobj->evalMethod(*ctr_ctor, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "Counter::evalMethod(ctor)")) rc = 1;
        }
        if (ctr_dtor) {
            ctrobj->evalMethod(*ctr_dtor, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "Counter::evalMethod(dtor)")) rc = 1;
        }
        if (mtx_dtor) {
            mtxobj->evalMethod(*mtx_dtor, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "Mutex::evalMethod(dtor)")) rc = 1;
        }
        if (mtx_copy) {
            mtxobj->evalMethod(*mtx_copy, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "ILLEGAL-EXPLICIT-METHOD-CALL", "Mutex::evalMethod(copy)")) rc = 1;
        }

        // 7. Positive controls: normal method, memberGate, static method, and intact object state
        ValueHolder nres(vobj->evalMethod(*normal, nullptr, &xsink), &xsink);
        if (xsink || nres->getAsBigInt() != 42) {
            xsink.clear();
            rc = fail("positive control evalMethod(getN) != 42");
        }
        ReferenceHolder<QoreListNode> mg_args(new QoreListNode(autoTypeInfo), &xsink);
        mg_args->push(new QoreStringNode("abc"), &xsink);
        ValueHolder mgres(vobj->evalMethod(*mg, *mg_args, &xsink), &xsink);
        if (xsink || mgres->getType() != NT_STRING || std::strcmp(mgres->get<const QoreStringNode>()->c_str(), "mg:abc") != 0) {
            xsink.clear();
            rc = fail("positive control evalMethod(memberGate)");
        }
        ValueHolder sres(QoreObject::evalStaticMethod(*sm, nullptr, &xsink), &xsink);
        if (xsink || sres->getAsBigInt() != 123) {
            xsink.clear();
            rc = fail("positive control evalStaticMethod(sfn) != 123");
        }
        ValueHolder ctr_cnt(ctrobj->evalMethod("getCount", nullptr, &xsink), &xsink);
        if (xsink || ctr_cnt->getAsBigInt() != 5) {
            xsink.clear();
            rc = fail("positive control Counter::getCount != 5");
        }

        // 8. class_ctx static overloads on non-static methods (m17, m19)
        QoreObject::evalStaticMethod(*normal, vcls, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethod(normal, class_ctx)")) rc = 1;
        QoreObject::evalStaticMethodVariant(*normal, vcls, normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethodVariant(normal, class_ctx, normal_v)")) rc = 1;

        // 9. S1: foreign variants, pseudo-methods in evalMethod*, execConstructorVariant, evalPseudoMethod, evalFunction
        QoreObject::evalStaticMethodVariant(*sm, normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethodVariant(sm, normal_v)")) rc = 1;
        QoreObject::evalStaticMethodVariant(*sm, vcls, normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethodVariant(sm, class_ctx, normal_v)")) rc = 1;
        vobj->evalMethodVariant(*normal, other_normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalMethodVariant(normal, other_normal_v)")) rc = 1;
        vobj->evalMethodVariant(*normal, vcls, other_normal_v, nullptr, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalMethodVariant(normal, class_ctx, other_normal_v)")) rc = 1;

        const QoreClass* str_pseudo = qore_pseudo_get_class(NT_STRING);
        const QoreMethod* pseudo_size = str_pseudo ? str_pseudo->findLocalMethod("size") : nullptr;
        const QoreExternalMethodVariant* pseudo_size_v = pseudo_size
            ? static_cast<const QoreExternalMethodVariant*>(pseudo_size->getFunction()->getFirstVariant()) : nullptr;
        if (!str_pseudo || !pseudo_size || !pseudo_size_v) {
            rc = fail("pseudo-class lookup failed");
        } else {
            vobj->evalMethod(*pseudo_size, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "evalMethod(pseudo_size)")) rc = 1;
            vobj->evalMethodVariant(*pseudo_size, pseudo_size_v, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "evalMethodVariant(pseudo_size, pseudo_size_v)")) rc = 1;
            QoreObject::evalStaticMethod(*pseudo_size, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "evalStaticMethod(pseudo_size)")) rc = 1;
            pseudo_size->execManaged(vobj, nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "pseudo_size->execManaged(vobj)")) rc = 1;

            // evalPseudoMethod with non-pseudo method or foreign variant
            SimpleRefHolder<QoreStringNode> sv(new QoreStringNode("hello"));
            str_pseudo->evalPseudoMethod(normal, nullptr, QoreValue(*sv), nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "evalPseudoMethod(normal)")) rc = 1;
            str_pseudo->evalPseudoMethod(pseudo_size, normal_v, QoreValue(*sv), nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "evalPseudoMethod(pseudo_size, normal_v)")) rc = 1;
            // BUILTIN variant of another pseudo-method (<string>::size() passed to <list>::size()): passes
            // dynamic_cast<const BuiltinNormalMethodVariantBase*>() and must be refused by hasVariant()
            const QoreClass* list_pseudo = qore_pseudo_get_class(NT_LIST);
            const QoreMethod* list_pseudo_size = list_pseudo ? list_pseudo->findLocalMethod("size") : nullptr;
            if (!list_pseudo || !list_pseudo_size) {
                rc = fail("list pseudo-class lookup failed");
            } else {
                ReferenceHolder<QoreListNode> lv(new QoreListNode(autoTypeInfo), &xsink);
                lv->push(1, &xsink);
                list_pseudo->evalPseudoMethod(list_pseudo_size, pseudo_size_v, QoreValue(*lv), nullptr, &xsink).discard(&xsink);
                if (!expect_err(xsink, "METHOD-ERROR", "evalPseudoMethod(<list>::size, <string>::size_v)")) rc = 1;
            }
            vcls->evalPseudoMethod(pseudo_size, pseudo_size_v, QoreValue(*sv), nullptr, &xsink).discard(&xsink);
            if (!expect_err(xsink, "METHOD-ERROR", "non_pseudo_cls->evalPseudoMethod")) rc = 1;
            // positive control: legitimate evalPseudoMethod still works
            ValueHolder pval(str_pseudo->evalPseudoMethod(pseudo_size, pseudo_size_v, QoreValue(*sv), nullptr, &xsink), &xsink);
            if (xsink || pval->getAsBigInt() != 5) {
                xsink.clear();
                rc = fail("positive control evalPseudoMethod(size) != 5");
            }
        }

        // execConstructorVariant with non-constructor variant or constructor variant of another class
        if (QoreObject* bad = vcls->execConstructorVariant(normal_v, nullptr, &xsink)) {
            bad->deref(&xsink);
            rc = fail("execConstructorVariant(normal_v) unexpectedly returned object");
        }
        if (!expect_err(xsink, "METHOD-ERROR", "execConstructorVariant(normal_v)")) rc = 1;
        if (QoreObject* bad = vcls->execConstructorVariant(dtor_v, nullptr, &xsink)) {
            bad->deref(&xsink);
            rc = fail("execConstructorVariant(dtor_v) unexpectedly returned object");
        }
        if (!expect_err(xsink, "METHOD-ERROR", "execConstructorVariant(dtor_v)")) rc = 1;
        if (QoreObject* bad = vcls->execConstructorVariant(other_ctor_v, nullptr, &xsink)) {
            bad->deref(&xsink);
            rc = fail("execConstructorVariant(other_ctor_v) unexpectedly returned object");
        }
        if (!expect_err(xsink, "METHOD-ERROR", "execConstructorVariant(other_ctor_v)")) rc = 1;
        // positive control: valid execConstructorVariant works (builtin Counter constructor)
        const QoreExternalMethodVariant* ctr_ctor_v = ctr_ctor
            ? static_cast<const QoreExternalMethodVariant*>(ctr_ctor->getFunction()->getFirstVariant()) : nullptr;
        if (QoreObject* ok_c = ctrcls->execConstructorVariant(ctr_ctor_v, nullptr, &xsink)) {
            ok_c->deref(&xsink);
            if (xsink) { xsink.clear(); rc = fail("positive control execConstructorVariant(Counter) deref failed"); }
        } else {
            xsink.clear();
            rc = fail("positive control execConstructorVariant(Counter) failed");
        }

        // QoreExternalFunction::evalFunction with foreign variant, method variant, or method function
        fn_a->evalFunction(fn_b_v, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalFunction(fn_a, fn_b_v)")) rc = 1;
        fn_a->evalFunction(dtor_v, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "evalFunction(fn_a, dtor_v)")) rc = 1;
        normal->getFunction()->evalFunction(nullptr, nullptr, pgm, &xsink).discard(&xsink);
        if (!expect_err(xsink, "METHOD-ERROR", "method_func->evalFunction()")) rc = 1;
        // positive control: legitimate evalFunction works
        ValueHolder faval(fn_a->evalFunction(fn_a->getFirstVariant(), nullptr, pgm, &xsink), &xsink);
        if (xsink || faval->getAsBigInt() != 10) {
            xsink.clear();
            rc = fail("positive control evalFunction(fn_a) != 10");
        }

        // 10. Builtin class with a static method named "copy" (decides by function type -> MT_Static, NOT MT_Copy!)
        {
            QoreClass* bsc = new QoreClass("BuiltinStaticCopy", "Qore", QDOM_DEFAULT);
            bsc->addStaticMethod("copy",
                [](const QoreListNode*, RuntimeConfig&, ExceptionSink*) -> QoreValue { return 314; },
                Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 0);
            const QoreMethod* bsc_copy = bsc->findLocalStaticMethod("copy");
            if (!bsc_copy || bsc_copy->getMethodType() != MT_Static) {
                rc = fail("BuiltinStaticCopy::copy getMethodType() != MT_Static");
            } else {
                const QoreExternalMethodVariant* bsc_copy_v =
                    static_cast<const QoreExternalMethodVariant*>(bsc_copy->getFunction()->getFirstVariant());
                ValueHolder r1(QoreObject::evalStaticMethod(*bsc_copy, nullptr, &xsink), &xsink);
                if (xsink || r1->getAsBigInt() != 314) {
                    xsink.clear();
                    rc = fail("BuiltinStaticCopy evalStaticMethod(copy) != 314");
                }
                ValueHolder r2(QoreObject::evalStaticMethodVariant(*bsc_copy, bsc_copy_v, nullptr, &xsink), &xsink);
                if (xsink || r2->getAsBigInt() != 314) {
                    xsink.clear();
                    rc = fail("BuiltinStaticCopy evalStaticMethodVariant(copy) != 314");
                }
            }
            QoreProgram* bpgm = new QoreProgram(PO_MODERN);
            bpgm->getRootNS()->addSystemClass(bsc);
            bpgm->parse(
                "%modern\n"
                "%requires reflection\n"
                "hash<auto> sub probe_builtin_static_copy() {\n"
                "    Class cls = Class::forName(\"BuiltinStaticCopy\");\n"
                "    hash<auto> rv = {};\n"
                "    rv.getStatic = cls.getStaticMethod(\"copy\").call();\n"
                "    rv.findStatic = cast<StaticMethod>(cls.findStaticMethod(\"copy\").method).call();\n"
                "    rv.getStaticVar = cls.getStaticVariant(\"copy\").call();\n"
                "    rv.newStatic = (new StaticMethod(\"BuiltinStaticCopy\", \"copy\")).call();\n"
                "    rv.hasCopy = cls.hasCopyMethod();\n"
                "    rv.staticNames = map $1.getName(), cls.getStaticMethods();\n"
                "    try { cls.getNormalMethod(\"copy\"); rv.getNormal = \"OK\"; } catch (hash<ExceptionInfo> ex) { rv.getNormal = ex.err; }\n"
                "    return rv;\n"
                "}\n",
                "builtin-static-copy", &xsink, &xsink, 0);
            if (xsink) {
                xsink.handleExceptions();
                rc = fail("BuiltinStaticCopy reflection parse failed");
            } else {
                ValueHolder hval(bpgm->callFunction("probe_builtin_static_copy", nullptr, &xsink), &xsink);
                if (xsink || hval->getType() != NT_HASH) {
                    xsink.handleExceptions();
                    rc = fail("BuiltinStaticCopy reflection call failed");
                } else {
                    const QoreHashNode* h = hval->get<const QoreHashNode>();
                    if (h->getKeyValue("getStatic").getAsBigInt() != 314
                            || h->getKeyValue("findStatic").getAsBigInt() != 314
                            || h->getKeyValue("getStaticVar").getAsBigInt() != 314
                            || h->getKeyValue("newStatic").getAsBigInt() != 314
                            || h->getKeyValue("hasCopy").getAsBool() != false) {
                        rc = fail("BuiltinStaticCopy reflection assertions failed");
                    }
                    QoreStringValueHelper gn(h->getKeyValue("getNormal"));
                    if (std::strcmp(gn->c_str(), "UNKNOWN-METHOD") != 0) {
                        rc = fail("BuiltinStaticCopy getNormalMethod(copy) != UNKNOWN-METHOD");
                    }
                }
            }
            bpgm->deref(&xsink);
        }

        // 11. N4: deleted-owner fixed domain-free builtin variant still succeeds even when sibling variant has a domain
        {
            struct DummyPrivateData : public AbstractPrivateData {};
            QoreProgram* opgm = new QoreProgram(PO_MODERN);
            QoreBuiltinClass* dcls = new QoreBuiltinClass(opgm, "DomDual", "Qore", QDOM_DEFAULT);
            qore_classid_t dcid = dcls->getID();
            dcls->addConstructor(
                [](QoreObject* self, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
                    self->setPrivate(self->getClass()->getID(), new DummyPrivateData());
                },
                Public, QCF_NO_FLAGS, QDOM_DEFAULT, 0);
            dcls->addMethod("op",
                [](QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) -> QoreValue { return 11; },
                Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 0);
            dcls->addMethod("op",
                [](QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) -> QoreValue { return 22; },
                Public, QCF_NO_FLAGS, QDOM_FILESYSTEM, bigIntTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "p");
            opgm->getRootNS()->addSystemClass(dcls);
            const QoreClass* live_dcls = opgm->findClass("DomDual", &xsink);
            const QoreMethod* dm = live_dcls ? live_dcls->findLocalMethod("op") : nullptr;
            const QoreExternalMethodVariant* no_dom_v = nullptr;
            if (dm) {
                QoreExternalFunctionIterator fi(*dm->getFunction());
                while (fi.next()) {
                    const QoreExternalMethodVariant* mv = static_cast<const QoreExternalMethodVariant*>(fi.getVariant());
                    if (mv->numParams() == 0) {
                        no_dom_v = mv;
                        break;
                    }
                }
            }
            QoreObject* dobj_raw = live_dcls ? live_dcls->execConstructor(nullptr, &xsink) : nullptr;
            ValueHolder dobj_h(dobj_raw ? QoreValue(dobj_raw) : QoreValue(), &xsink);
            (void)dcid;
            if (xsink || !dm || !no_dom_v || !dobj_raw) {
                xsink.handleExceptions();
                rc = fail("N4 DomDual setup failed");
            } else {
                opgm->deref(&xsink);
                opgm = nullptr;
                // Fixed domain-free variant succeeds even after owning Program is deleted (N4)
                ValueHolder r(dobj_raw->evalMethodVariant(*dm, no_dom_v, nullptr, &xsink), &xsink);
                if (xsink || r->getAsBigInt() != 11) {
                    xsink.handleExceptions();
                    rc = fail("N4 fixed domain-free variant after deleted owner failed");
                }
                // Without a fixed variant, the sibling FILESYSTEM variant triggers deleted-owner refusal
                dobj_raw->evalMethod(*dm, nullptr, &xsink).discard(&xsink);
                if (!expect_err(xsink, "PROGRAM-ERROR", "N4 evalMethod(unfixed) after deleted owner")) rc = 1;
            }
            if (opgm) {
                opgm->deref(&xsink);
            }
        }

        // 12. Imported class via Program::importClass(): methods share variant pointers from the source class, so
        // evalMethodVariant(), evalStaticMethodVariant(), and execConstructorVariant() with variants from the
        // imported method's own list must succeed, while a variant of another method of the same imported class is refused.
        {
            ValueHolder imp_vh(pgm->callFunction("make_imported_pgm", nullptr, &xsink), &xsink);
            if (xsink || imp_vh->getType() != NT_OBJECT) {
                xsink.handleExceptions();
                rc = fail("make_imported_pgm() failed");
            } else {
                QoreObject* imp_pgm_obj = imp_vh->get<QoreObject>();
                ReferenceHolder<QoreProgram> imp_pgm(
                    static_cast<QoreProgram*>(imp_pgm_obj->getReferencedPrivateData(CID_PROGRAM, &xsink)), &xsink);
                if (xsink || !imp_pgm) {
                    xsink.handleExceptions();
                    rc = fail("getReferencedPrivateData(CID_PROGRAM) failed");
                } else {
                    const QoreClass* imp_cls = imp_pgm->findClass("V", &xsink);
                    const QoreMethod* imp_ctor = imp_cls ? imp_cls->findLocalMethod("constructor") : nullptr;
                    const QoreMethod* imp_getN = imp_cls ? imp_cls->findLocalMethod("getN") : nullptr;
                    const QoreMethod* imp_getOther = imp_cls ? imp_cls->findLocalMethod("getOther") : nullptr;
                    const QoreMethod* imp_sfn = imp_cls ? imp_cls->findLocalStaticMethod("sfn") : nullptr;
                    if (xsink || !imp_cls || !imp_ctor || !imp_getN || !imp_getOther || !imp_sfn) {
                        xsink.handleExceptions();
                        rc = fail("imported class V method lookup failed");
                    } else {
                        const QoreExternalMethodVariant* imp_ctor_v =
                            static_cast<const QoreExternalMethodVariant*>(imp_ctor->getFunction()->getFirstVariant());
                        const QoreExternalMethodVariant* imp_getN_v =
                            static_cast<const QoreExternalMethodVariant*>(imp_getN->getFunction()->getFirstVariant());
                        const QoreExternalMethodVariant* imp_getOther_v =
                            static_cast<const QoreExternalMethodVariant*>(imp_getOther->getFunction()->getFirstVariant());
                        const QoreExternalMethodVariant* imp_sfn_v =
                            static_cast<const QoreExternalMethodVariant*>(imp_sfn->getFunction()->getFirstVariant());

                        // Enter imp_pgm so user-defined methods/constructors of the imported class have a valid tlpd
                        QoreExternalProgramContextHelper pch(&xsink, *imp_pgm);
                        if (xsink) {
                            xsink.handleExceptions();
                            rc = fail("QoreExternalProgramContextHelper(imp_pgm) failed");
                        } else {
                            // Positive: execConstructorVariant on imported class
                            QoreObject* imp_obj_raw = imp_cls->execConstructorVariant(imp_ctor_v, nullptr, &xsink);
                            ValueHolder imp_obj_h(imp_obj_raw ? QoreValue(imp_obj_raw) : QoreValue(), &xsink);
                            if (xsink || !imp_obj_raw) {
                                xsink.handleExceptions();
                                rc = fail("imported class execConstructorVariant(imp_ctor_v) failed");
                            } else {
                                // Positive: evalMethodVariant (both overloads) on imported class
                                ValueHolder r1(imp_obj_raw->evalMethodVariant(*imp_getN, imp_getN_v, nullptr, &xsink), &xsink);
                                if (xsink || r1->getAsBigInt() != 42) {
                                    xsink.handleExceptions();
                                    rc = fail("imported class evalMethodVariant(imp_getN, imp_getN_v) != 42");
                                }
                                ValueHolder r2(imp_obj_raw->evalMethodVariant(*imp_getN, imp_cls, imp_getN_v, nullptr, &xsink), &xsink);
                                if (xsink || r2->getAsBigInt() != 42) {
                                    xsink.handleExceptions();
                                    rc = fail("imported class evalMethodVariant(imp_getN, imp_cls, imp_getN_v) != 42");
                                }
                                // Positive: evalStaticMethodVariant (both overloads) on imported class
                                ValueHolder r3(QoreObject::evalStaticMethodVariant(*imp_sfn, imp_sfn_v, nullptr, &xsink), &xsink);
                                if (xsink || r3->getAsBigInt() != 123) {
                                    xsink.handleExceptions();
                                    rc = fail("imported class evalStaticMethodVariant(imp_sfn, imp_sfn_v) != 123");
                                }
                                ValueHolder r4(QoreObject::evalStaticMethodVariant(*imp_sfn, imp_cls, imp_sfn_v, nullptr, &xsink), &xsink);
                                if (xsink || r4->getAsBigInt() != 123) {
                                    xsink.handleExceptions();
                                    rc = fail("imported class evalStaticMethodVariant(imp_sfn, imp_cls, imp_sfn_v) != 123");
                                }
                                // Negative: variant of another method of the same imported class is refused
                                imp_obj_raw->evalMethodVariant(*imp_getN, imp_getOther_v, nullptr, &xsink).discard(&xsink);
                                if (!expect_err(xsink, "METHOD-ERROR", "imported class evalMethodVariant(imp_getN, imp_getOther_v)")) rc = 1;
                                QoreObject::evalStaticMethodVariant(*imp_sfn, imp_getN_v, nullptr, &xsink).discard(&xsink);
                                if (!expect_err(xsink, "METHOD-ERROR", "imported class evalStaticMethodVariant(imp_sfn, imp_getN_v)")) rc = 1;
                                QoreObject* bad_ctor_obj = imp_cls->execConstructorVariant(imp_getN_v, nullptr, &xsink);
                                if (bad_ctor_obj) {
                                    bad_ctor_obj->deref(&xsink);
                                }
                                if (!expect_err(xsink, "METHOD-ERROR", "imported class execConstructorVariant(imp_getN_v)")) rc = 1;
                            }
                        }
                    }
                }
            }
        }

        }
        pgm->deref(&xsink);
        if (xsink) {
            xsink.handleExceptions();
            rc = 1;
        }
    }

    qore_cleanup();
    if (!rc) {
        std::printf("reflection-special-methods-cpp: ok\n");
    }
    return rc;
}
