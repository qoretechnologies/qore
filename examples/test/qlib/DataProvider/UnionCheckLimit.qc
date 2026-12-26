# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

#! The checks of one value in the alternatives of unions are limited; the limit changes no other result
/** Each UnionCheckLimit-<part>.qtest runs a part of the cases (see addPartCase())
*/
class UnionCheckLimitBase inherits QUnit::Test {
    private {
        const Limit = "SCHEMA-CHECK-LIMIT-ERROR";

        #! The first matching alternative is taken
        QoreUnionDataType any_match = makeUnion(False);

        #! Exactly one alternative can match
        QoreUnionDataType one_match = makeUnion(True);

        #! The part of the cases that this test runs
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "small values have the same results as before", \smallTest());
        addPartCase(1, "large flat values are accepted", \flatTest());
        addPartCase(1, "a check leaves no budget behind", \budgetTest());
        addPartCase(9, "a check that did not end its unions leaves no count behind", \leftCountTest());
        addPartCase(9, "a check that ends at the stack limit leaves no count behind", \stackLimitTest());
        addPartCase(1, "a type that is restored from its description has the limit", \restoredTest());
        addPartCase(2, "a small deep value ends with the error of the limit", \deepTest());
        addPartCase(2, "the nested alternatives of single values are counted", \singleTest());
        addPartCase(2, "the error keeps its code in other types", \codeTest());
        addPartCase(3, "a list or a hash without declared fields has one limit", \oneLimitTest());
        addPartCase(4, "a part is counted when it is checked", \countTest());
        addPartCase(5, "a check of a long list or a wide hash counts as more than one", \wideTest());
        addPartCase(6, "a long list of records is accepted", \recordsTest(), (10, 25000, "ok"));
        addPartCase(7, "no value can use more than five million checks", \endTest());
        addPartCase(7, "a cancelled check ends at once", \cancelTest());
        addPartCase(8, "a very long list of records is accepted", \releaseRecordsTest(), (10, "ok"));
        addPartCase(8, "a very long list of records with one more alternative is not", \releaseRecordsTest(), (11, Limit));
        set_return_value(main());
    }

    #! Adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns a union with two kinds of node that have the same field for their children, and a leaf
    private static QoreUnionDataType makeUnion(bool exclusive) {
        code kind = AbstractDataProviderType sub (string name) {
            return AbstractDataProviderTypeMap."*string".copyWithConstraints(<DataTypeConstraintInfo>{
                "enum_values": (name,),
            });
        };
        HashDataType all("all");
        HashDataType any("any");
        HashDataType leaf("leaf");
        QoreUnionDataType rv((all, any, leaf));
        if (exclusive) {
            rv = cast<QoreUnionDataType>(rv.copyWithConstraints(<DataTypeConstraintInfo>{"exclusive_union": True}));
        }
        leaf.addField(new QoreDataField("kind", "the kind", kind("leaf")));
        leaf.addField(new QoreDataField("name", "the name", StringType));
        foreach HashDataType node in ((all, any)) {
            node.addField(new QoreDataField("kind", "the kind", kind(node.getName())));
            node.addField(new QoreDataField("nodes", "the children", new ListDataType("list<node>", rv)));
        }
        return rv;
    }

    #! Skips the test case if the module does not limit the checks
    /** The checks of a value with many levels would then take very long; the module that is loaded is asked, as it can
        be another one than that of this source tree
    */
    private requireLimit() {
        try {
            # the class that counts the checks is not known in modules without the limit
            Program p(PO_NEW_STYLE);
            p.parse("%requires DataProvider\nint sub mode() { return ValueCheckAccess::Counted; }\n",
                "limit");
        } catch (hash<ExceptionInfo> ex) {
            testSkip(sprintf("%y has no limit of the checks: %s", get_module_hash().DataProvider.filename, ex.err));
        }
    }

    #! Returns nested nodes, whose leaf is not valid if \a name is not a string
    private static hash<auto> makeNode(int levels, *string kind, auto name = "n") {
        hash<auto!> rv = {};
        rv.name = name;
        for (int i = 0; i < levels; ++i) {
            hash<auto!> node = {};
            node.nodes = (rv,);
            if (kind) {
                node.kind = kind;
            }
            rv = node;
        }
        return rv;
    }

    private string check(AbstractDataProviderType type, auto value) {
        try {
            type.acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
        return "ok";
    }

    private smallTest() {
        foreach int levels in (1, 2, 3) {
            foreach string kind in ("all", "any") {
                foreach QoreUnionDataType type in ((any_match, one_match)) {
                    string label = sprintf("%d levels, %s, %y", levels, kind, type.getConstraints());
                    assertEq("ok", check(type, makeNode(levels, kind)), label);
                    assertEq("TYPE-VALUE-ERROR", check(type, makeNode(levels, kind, {})), label + ", bad leaf");
                    assertEq("TYPE-VALUE-ERROR", check(type, makeNode(levels, "other")), label + ", unknown kind");
                    assertEq("TYPE-VALUE-ERROR", check(type, makeNode(levels, "leaf")), label + ", other kind");
                }
            }
            assertEq("ok", check(any_match, makeNode(levels)), "no kind: the first alternative is taken");
            assertEq("TYPE-VALUE-ERROR", check(any_match, makeNode(levels, NOTHING, {})), "no kind, bad leaf");
            assertEq("TYPE-VALUE-ERROR", check(one_match, makeNode(levels)), "no kind: two alternatives match");
        }
    }

    private flatTest() {
        list<auto!> l = ();
        for (int i = 0; i < 10000; ++i) {
            hash<auto> leaf = {"name": "n" + i};
            push l, leaf;
        }
        foreach QoreUnionDataType type in ((any_match, one_match)) {
            assertEq("ok", check(new ListDataType("list<node>", type), l), "a list of nodes");
            hash<auto!> node = {};
            node.kind = "any";
            node.nodes = l;
            assertEq("ok", check(type, node), "the list is in an alternative");
        }
    }

    private deepTest() {
        requireLimit();
        assertEq("ok", check(one_match, makeNode(40, "any")), "many levels with their kinds");
        try {
            one_match.acceptsValue(makeNode(40, NOTHING, "a text of the value"));
            fail("the check was not ended");
        } catch (hash<ExceptionInfo> ex) {
            assertEq(Limit, ex.err);
            assertRegex("check of the value was ended", ex.desc);
            assertFalse(ex.desc =~ /a text of the value/, "the value is not given");
        }
        assertEq(Limit, check(any_match, makeNode(40, NOTHING, {})), "each alternative refuses the leaf");
        # the next check starts again
        assertEq("ok", check(one_match, makeNode(3, "any")));
        assertEq("TYPE-VALUE-ERROR", check(one_match, makeNode(3)));
    }

    #! Returns a union of nested unions; each has the inner one in two alternatives, which take only the text "a"
    private static AbstractDataProviderType makeSingle(int levels) {
        AbstractDataProviderType rv = AbstractDataProviderTypeMap."string".copyWithConstraints(
            <DataTypeConstraintInfo>{"enum_values": ("a",)});
        for (int i = 0; i < levels; ++i) {
            HashDataType other("h");
            list<AbstractDataProviderType> types = (rv, other, rv);
            rv = new QoreUnionDataType(types);
        }
        return rv;
    }

    private singleTest() {
        foreach int levels in (1, 2, 4) {
            ListDataType type("list", makeSingle(levels));
            assertEq("ok", check(type, ("a", "a")), sprintf("%d levels", levels));
            assertEq("TYPE-VALUE-ERROR", check(type, ("a", "b")), sprintf("%d levels, bad element", levels));
        }
        requireLimit();
        # one level of alternatives does not multiply anything, so a long list can be checked
        assertEq("ok", check(new ListDataType("list", makeSingle(1)), (map "a", xrange(1, 20000))), "long list");
        list<AbstractDataProviderType> texts = ();
        for (int i = 0; i < 150; ++i) {
            push texts, AbstractDataProviderTypeMap."string".copyWithConstraints(<DataTypeConstraintInfo>{
                "enum_values": ("t" + i,),
            });
        }
        assertEq("ok", check(new ListDataType("list", new QoreUnionDataType(texts)), (map "t149", xrange(0, 1000))),
            "long list of values with many alternatives");
        # the checks of all elements are counted together; the size of its name limits the nesting of such a union
        list<AbstractDataProviderType> types = (makeSingle(8), AbstractDataProviderTypeMap."string");
        ListDataType type("list", new QoreUnionDataType(types));
        assertEq("ok", check(type, ("b",)), "many levels, one element");
        assertEq(Limit, check(type, (map "b", xrange(1, 30))), "many levels, many elements");
    }

    private codeTest() {
        requireLimit();
        assertTrue(AbstractDataProviderType::isAlternativeCheckFailure(Limit));
        # an error that ends the work of the thread is not taken as a refusal by the last alternative either
        foreach string err in (("STACK-LIMIT-EXCEEDED", "THREAD-CANCELLED", "PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT",
                "SANDBOX-MEMORY-LIMIT")) {
            QoreUnionDataType type((AbstractDataProviderTypeMap."int", new ErrorType(err)));
            assertEq(err, check(type, "x"), err);
        }
        hash<auto> deep = makeNode(40);
        HashDataType record("record");
        record.addField(new QoreDataField("node", "a node", one_match));
        assertEq(Limit, check(record, {"node": deep}), "field");
        assertEq(Limit, check(new ListDataType("records", record), ({"node": deep},)), "list of hashes");
        assertEq(Limit, check(new SoftListDataType(record), {"node": deep}), "soft list");
        HashDataType map_type("map");
        map_type.setDefaultOtherFieldType(one_match);
        assertEq(Limit, check(map_type, {"a": deep}), "undeclared field");
        # the second alternative accepts the value if the error is taken as a refusal
        assertEq(Limit, check(new QoreUnionDataType((record, AbstractDataProviderTypeMap."hash")),
            {"node": deep}), "alternative");
        assertEq(Limit, check(new QoreUnionDataType((record, AbstractDataProviderTypeMap."hash"))
            .copyWithConstraints(<DataTypeConstraintInfo>{"exclusive_union": True}), {"node": deep}),
            "exclusive alternative");
    }

    private oneLimitTest() {
        requireLimit();
        # each element needs less than the limit of one value, and all together more than that of the list
        hash<auto> part = makeNode(8);
        assertEq("TYPE-VALUE-ERROR", check(one_match, part), "one part");
        # the first match ends the check of each element of this union, so its elements are accepted
        assertEq("ok", check(any_match, part));
        HashDataType fallback("fallback");
        fallback.addField(new QoreDataField("nodes", "any nodes", AbstractDataProviderTypeMap."auto"));
        QoreUnionDataType type((one_match, fallback));
        assertEq("ok", check(type, part), "the second alternative accepts the part");
        list<auto!> l = ();
        hash<auto!> h = {};
        for (int i = 0; i < 20; ++i) {
            push l, part;
            h{"k" + i} = part;
        }
        assertEq(Limit, check(new ListDataType("parts", type), l), "list");
        assertEq(Limit, check(new SoftListDataType(type), l), "soft list");
        HashDataType map_type("map");
        map_type.setDefaultOtherFieldType(type);
        assertEq(Limit, check(map_type, h), "hash");

        # an element that needs more than the limit of its own parts ends the check, also in a long list, whose limit
        # is higher
        hash<auto> leaf = {"name": "n"};
        l = ();
        for (int i = 0; i < 1000; ++i) {
            push l, leaf;
        }
        assertEq("ok", check(new ListDataType("nodes", one_match), l), "long list");
        push l, makeNode(12);
        assertEq(Limit, check(new ListDataType("nodes", one_match), l), "long list with a small deep element");
    }

    #! Returns hash types that each have a mandatory field of their own as the first of their fields
    private static list<HashDataType> makeRecordTypes(int count, int members) {
        list<HashDataType> rv = ();
        for (int i = 0; i < count; ++i) {
            HashDataType type("record" + i);
            type.addField(new QoreDataField("id" + i, "the ID", IntType));
            for (int f = 1; f < members; ++f) {
                type.addField(new QoreDataField("f" + f, "a field", AbstractDataProviderTypeMap."*int"));
            }
            push rv, type;
        }
        return rv;
    }

    private countTest() {
        # an alternative that refuses a record at its first field does not check the others; the last one matches
        foreach list<int> n in (((10, 20, 10000), (150, 5, 1000))) {
            (int count, int members, int records) = (n[0], n[1], n[2]);
            hash<auto!> record = {};
            record{"id" + (count - 1)} = 1;
            for (int f = 1; f < members; ++f) {
                record{"f" + f} = f;
            }
            list<auto!> l = ();
            for (int i = 0; i < records; ++i) {
                push l, record;
            }
            assertEq("ok", check(new ListDataType("records", new QoreUnionDataType(makeRecordTypes(count, members))),
                l), sprintf("%d records of %d members with %d alternatives", records, members, count));
        }

        requireLimit();
        AbstractDataProviderType int_type = AbstractDataProviderTypeMap."int";
        # each alternative checks each element of a list and each field of a hash
        list<auto!> l = ();
        hash<auto!> h = {};
        for (int i = 0; i < 1000; ++i) {
            push l, i;
            h{"k" + i} = i;
        }
        HashDataType map_type("map");
        map_type.setDefaultOtherFieldType(int_type);
        HashDataType record_type("record");
        map record_type.addField(new QoreDataField($1, "a field", int_type)), keys h;
        hash<string, hash<auto>> types = {
            "list": {"type": new ListDataType("ints", int_type), "value": l},
            "soft list": {"type": new SoftListDataType(int_type), "value": l},
            "hash": {"type": map_type, "value": h},
            "hash with declared fields": {"type": record_type, "value": h},
        };
        foreach hash<auto> i in (types.pairIterator()) {
            foreach hash<auto> c in (({"n": 10, "exp": "TYPE-VALUE-ERROR"}, {"n": 150, "exp": Limit})) {
                list<AbstractDataProviderType> alternatives = ();
                for (int j = 0; j < c.n; ++j) {
                    push alternatives, i.value.type;
                }
                assertEq(c.exp, check(new QoreUnionDataType(alternatives)
                    .copyWithConstraints(<DataTypeConstraintInfo>{"exclusive_union": True}), i.value.value),
                    sprintf("%s, %d alternatives", i.key, c.n));
            }
        }
    }

    private wideTest() {
        requireLimit();
        # nested alternatives that all refuse the value at the last level: the lists at the first element, and the hash
        # at its only declared field
        AbstractDataProviderType int_type = AbstractDataProviderTypeMap."int";
        HashDataType record("record");
        record.addField(new QoreDataField("id", "the ID", int_type));
        hash<string, AbstractDataProviderType> types = {
            "list": new ListDataType("ints", int_type),
            "soft list": new SoftListDataType(int_type),
            "hash": record,
        };
        foreach hash<auto> i in (types.pairIterator()) {
            AbstractDataProviderType type = i.value;
            for (int level = 0; level < 5; ++level) {
                if (level) {
                    HashDataType holder("holder");
                    holder.addField(new QoreDataField("n", "the next level", type));
                    type = holder;
                }
                list<AbstractDataProviderType> alternatives = (type, type, type, type);
                if (!level) {
                    alternatives += (type, type);
                }
                type = new QoreUnionDataType(alternatives)
                    .copyWithConstraints(<DataTypeConstraintInfo>{"exclusive_union": True});
            }
            foreach int parts in (3, 1000) {
                list<auto!> l = ("not a number",);
                hash<auto!> h = {"id": "not a number"};
                for (int j = 1; j < parts; ++j) {
                    push l, j;
                    h{"k" + j} = j;
                }
                auto value = i.key == "hash" ? h : l;
                for (int level = 1; level < 5; ++level) {
                    value = {"n": value};
                }
                assertEq(parts == 3 ? "TYPE-VALUE-ERROR" : Limit, check(type, value),
                    sprintf("%s, %d parts", i.key, parts));
            }
        }
    }

    #! Returns a Program with the access to the count of the checks
    /** Only the modules of the library that count checks get it, and a module with the name of one that trusted code
        loads by its path
    */
    private static Program getAccessProgram(string src = "") {
        # the class is not known at parse time in a module without the limit
        Program p(PO_NEW_STYLE);
        p.loadModule(get_script_dir() + "/ValueCheckAccess/OpenApi3.qm");
        p.parse("ValueCheckAccess sub access() { return get_test_check_access(); }\n"
            "bool sub active() { return access().isInProgress(); }\n"
            "auto sub run(code c) { return access().run(1, c); }\n" + src, "access");
        return p;
    }

    private budgetTest() {
        requireLimit();
        Program p = getAccessProgram();
        assertFalse(p.callFunction("active"));
        assertTrue(p.callFunction("run", bool sub () { return p.callFunction("active"); }), "in the check");
        assertFalse(p.callFunction("active"), "after a check");
        assertTrue(p.callFunction("run", bool sub () {
            return p.callFunction("run", bool sub () { return p.callFunction("active"); }) && p.callFunction("active");
        }), "a check in a check does not end it");
        assertThrows("TEST-ERROR", sub () { p.callFunction("run", sub () { throw "TEST-ERROR"; }); });
        assertFalse(p.callFunction("active"), "after an exception");
        list<auto> values = (
            (one_match, makeNode(40)), (one_match, makeNode(1)),
            (new ListDataType("l", one_match), (makeNode(40),)),
            (new SoftListDataType(one_match), makeNode(40)),
        );
        foreach list<auto> i in (values) {
            assertNeq("ok", check(i[0], i[1]));
            assertFalse(p.callFunction("active"), "after a refused value: " + i[0].getName());
        }
    }

    #! The end of the outermost check resets the counts, also if the end of a union in it could not run
    private leftCountTest() {
        requireLimit();
        Program p = getAccessProgram("class LeftType inherits QoreDataType {\n"
            "    private { int mode; }\n"
            "    constructor(int mode) : QoreDataType(IntType) { self.mode = mode; }\n"
            "    auto acceptsValue(auto value) {\n"
            "        access().getCurrent().enter(mode);\n"
            "        throw \"STACK-LIMIT-EXCEEDED\", \"ended\";\n"
            "    }\n"
            "}\n"
            "object sub make(bool counted) {\n"
            "    return new LeftType(counted ? ValueCheckAccess::Counted : ValueCheckAccess::CountNested);\n"
            "}\n"
            "auto sub run_type(object type) { return access().run(1, auto sub () { return type.acceptsValue(1); }); }\n");
        foreach bool counted in ((True, False)) {
            AbstractDataProviderType left = p.callFunction("make", counted);
            HashDataType others("others");
            others.setDefaultOtherFieldType(left);
            hash<string, list<auto>> types = {
                "union": (new QoreUnionDataType((left, AbstractDataProviderTypeMap."int")), 1),
                "list": (new ListDataType("list", left), (1,)),
                "soft list": (new SoftListDataType(left), 1),
                "undeclared field": (others, {"a": 1}),
            };
            foreach hash<auto> i in (types.pairIterator()) {
                string msg = sprintf("%s, %s", i.key, counted ? "counted" : "nested");
                assertEq("STACK-LIMIT-EXCEEDED", check(i.value[0], i.value[1]), msg);
                assertEq((), refusedAfterCheck(), "after: " + msg);
            }
            assertThrows("STACK-LIMIT-EXCEEDED", sub () { p.callFunction("run_type", left); });
            assertEq((), refusedAfterCheck(), "after run()");
        }
    }

    #! The check of a deep value ends at different calls with stacks of different sizes
    private stackLimitTest() {
        requireLimit();
        if (!HAVE_MANAGE_STACK) {
            testSkip("no control of the stack size");
        }
        hash<auto> deep = makeNode(3000, "all");
        int default_size = get_default_thread_stack_size();
        on_exit set_default_thread_stack_size(default_size);
        for (int i = 0; i < 6; ++i) {
            set_default_thread_stack_size(1024 * 1024 + i * 10000);
            Queue q();
            background sub () {
                q.push(check(any_match, deep));
                q.push(refusedAfterCheck());
            }();
            assertEq("STACK-LIMIT-EXCEEDED", q.get(), "deep value " + i);
            assertEq((), q.get(), "after deep value " + i);
        }
    }

    #! Returns the errors of valid values that need no budget, one that needs more checks than one step, and a union
    private list<string> refusedAfterCheck() {
        HashDataType wide("wide");
        HashDataType others("others");
        others.setDefaultOtherFieldType(AbstractDataProviderTypeMap."int");
        hash<auto> value = map {"f" + $1: $1}, xrange(1, 250);
        map wide.addField(new QoreDataField($1, "a field", IntType)), keys value;
        list<auto> checks = (
            (wide, value), (others, value),
            (new ListDataType("list", AbstractDataProviderTypeMap."int"), (map $1, xrange(1, 250))),
            (new SoftListDataType(AbstractDataProviderTypeMap."int"), 1),
            (wide, value), (any_match, makeNode(3, "any")),
        );
        return map $1[2], (map $1 + check($1[0], $1[1]), checks), $1[2] != "ok";
    }

    private restoredTest() {
        requireLimit();
        AbstractDataProviderType type = AbstractDataProviderType::getFromGraph(one_match.getInfoGraph());
        assertEq("ok", check(type, makeNode(3, "any")));
        assertEq("TYPE-VALUE-ERROR", check(type, makeNode(3)));
        assertEq(Limit, check(type, makeNode(40)));
    }

    #! Checks a list of records of 20 fields; each is checked by all alternatives, of which the last one matches
    /** An alternative counts 3 checks for a record of 20 fields, and each field of the matching one counts one more
    */
    private recordsTest(int count, int records, string expected) {
        requireLimit();
        hash<auto!> record = {};
        record{"id" + (count - 1)} = 1;
        for (int f = 1; f < 20; ++f) {
            record{"f" + f} = f;
        }
        list<auto!> l = ();
        for (int i = 0; i < records; ++i) {
            push l, record;
        }
        assertEq(expected, check(new ListDataType("records", new QoreUnionDataType(makeRecordTypes(count, 20))), l),
            sprintf("%d records with %d alternatives", records, count));
    }

    #! With 10 alternatives, 100,000 records need 5,000,000 checks, which is the most that a value can use
    private releaseRecordsTest(int count, string expected) {
        if (Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("five million checks take too long in a debug build");
        }
        recordsTest(count, 100000, expected);
    }

    private endTest() {
        requireLimit();
        # each alternative with a field that the hash does not have counts 201 checks for a hash of 2000 members, and the
        # last one, which accepts every hash, 101; so each element needs 20,000 checks with 99 alternatives
        hash<auto!> h = map {"k" + $1: $1}, xrange(0, 2000);
        list<auto!> l = ();
        for (int i = 0; i < 250; ++i) {
            push l, h;
        }
        foreach hash<auto> i in (({"n": 99, "exp": "ok"}, {"n": 100, "exp": Limit})) {
            list<AbstractDataProviderType> types = makeRecordTypes(i.n, 1);
            push types, AbstractDataProviderTypeMap."hash";
            ListDataType type("list", new QoreUnionDataType(types));
            string err = "ok";
            try {
                type.acceptsValue(l);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
                assertRegex("more than 5000000 checks.*at least 409500 list elements.*shorter", ex.desc);
            }
            assertEq(i.exp, err, sprintf("%d alternatives", i.n + 1));
        }
    }

    #! Cancels a check from another thread and returns its error code
    /** @param last the type that waits for the cancellation in its first check
        @param type the type to check with
        @param value the value to check
    */
    private string cancel(CancelledType last, AbstractDataProviderType type, auto value) {
        Queue result();
        int tid = background sub () {
            on_exit result.push("ended");
            result.push(check(type, value));
        }();
        assertEq(0, last.started.waitForZero(5m), "the check has started");
        cancel_thread(tid);
        last.cancelled.dec();
        string rv = result.get();
        assertEq("ended", result.get());
        return rv;
    }

    private cancelTest() {
        foreach bool exclusive in (False, True) {
            # the check is cancelled in the first alternative, which refuses the value
            CancelledType refused(False);
            list<AbstractDataProviderType> types = (refused, AbstractDataProviderTypeMap."hash");
            QoreUnionDataType type(types);
            if (exclusive) {
                type = cast<QoreUnionDataType>(type.copyWithConstraints(
                    <DataTypeConstraintInfo>{"exclusive_union": True}));
            }
            assertEq("THREAD-CANCELLED", cancel(refused, new ListDataType("list", type), ({"a": 1}, {"a": 2})),
                exclusive ? "exactly one alternative" : "first alternative");
            assertEq(1, refused.calls, "no other element is checked");
        }

        requireLimit();
        # the check is cancelled at the first element of a list that an alternative accepts
        CancelledType accepted(True);
        list<AbstractDataProviderType> types = (new ListDataType("list", accepted), AbstractDataProviderTypeMap."int");
        assertEq("THREAD-CANCELLED", cancel(accepted, new QoreUnionDataType(types), (map $1, xrange(1, 1000))));
        assertLe(100, accepted.calls, "at most 100 checks after the cancellation");
    }
}

#! A type that lets another thread cancel its first check, and then accepts or refuses every value
class CancelledType inherits QoreDataType {
    public {
        int calls = 0;
        Counter started(1);
        Counter cancelled(1);
    }

    private {
        bool accepts;
    }

    constructor(bool accepts) : QoreDataType(accepts ? IntType : AutoType) {
        self.accepts = accepts;
    }

    auto acceptsValue(auto value) {
        if (++calls == 1) {
            defer_thread_cancel(sub () {
                started.dec();
                cancelled.waitForZero();
            });
        }
        if (!accepts) {
            throw "TYPE-VALUE-ERROR", "refused";
        }
        return value;
    }
}

#! A type whose check always ends with the same error
class ErrorType inherits QoreDataType {
    private {
        string err;
    }

    constructor(string err) : QoreDataType(StringType) {
        self.err = err;
    }

    auto acceptsValue(auto value) {
        throw err, "ended";
    }
}
