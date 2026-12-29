# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# getInfo() describes a type that several alternatives of a union refer to once for all of them.  Each alternative is
# complete, has examples of its own, and nothing is kept after the description or for another thread.

#! The most descriptions of types that are made for one description, as documented for getInfo()
const MadeLimit = 10000;

#! The longest time to wait for a thread, in milliseconds
const Guard = 120000;

hashdecl UnionInfoAddress {
    string street;
    *int number;
}

#! A record that is described with the ID of the thread that describes it
class ThreadType inherits HashDataType {
    constructor(string name) : HashDataType(name) {
    }

    string getDesc() {
        return sprintf("thread %d", gettid());
    }
}

#! A record whose description waits in the thread that is given
class WaitingType inherits ThreadType {
    public {
        Counter reached(1);
        Counter released(1);
        int waiting_tid = -1;
    }

    constructor(string name) : ThreadType(name) {
    }

    hash<DataTypeInfo> getInfo(*bool simple) {
        hash<DataTypeInfo> rv = ThreadType::getInfo(simple);
        if (gettid() == waiting_tid) {
            reached.dec();
            released.waitForZero(Guard);
        }
        return rv;
    }
}

/** Each UnionTypeInfo-<part>.qtest runs a part of the cases (see addPartCase())
*/
class UnionTypeInfoBase inherits QUnit::Test {
    private {
        #! The part of the cases that this test runs
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "a type in several alternatives counts once", \countOnceTest());
        addPartCase(2, "the type of other fields and a repeated union count once", \otherFieldsTest());
        addPartCase(2, "a union at two depths", \depthTest());
        addPartCase(2, "a cycle through a union", \cycleTest());
        addPartCase(3, "each alternative has examples of its own", \exampleTest());
        addPartCase(2, "a hashdecl in two alternatives", \hashdeclTest());
        addPartCase(3, "a union in a cycle does not count again", \cycleCountTest());
        addPartCase(3, "nothing is kept after a description", \nothingKeptTest());
        addPartCase(2, "two threads describe a union at the same time", \threadTest());
        set_return_value(main());
    }

    #! Adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! A record with the given number of fields whose types are different objects
    private static HashDataType getWide(string name, int size) {
        HashDataType rv(name);
        for (int i = 0; i < size; ++i) {
            rv.addField(new QoreDataField("f" + i, "a field", new QoreDataType(StringType)));
        }
        return rv;
    }

    #! A record with one field for each type
    private static HashDataType getRecord(string name, hash<string, AbstractDataProviderType> types) {
        HashDataType rv(name);
        foreach string field in (keys types) {
            rv.addField(new QoreDataField(field, "a field", types{field}));
        }
        return rv;
    }

    #! Returns the error of the description of a type, or an empty string
    private static string getError(AbstractDataProviderType type) {
        try {
            type.getInfo();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
        return "";
    }

    #! Returns a description without its keys: the type of a record's values is made again for each description
    private static auto withoutKeys(auto v) {
        switch (v.typeCode()) {
            case NT_HASH:
                return map {$1.key: UnionTypeInfoBase::withoutKeys($1.value)}, v.pairIterator(),
                    $1.key != "unique_key";
            case NT_LIST:
                return map UnionTypeInfoBase::withoutKeys($1), v;
        }
        return v;
    }

    countOnceTest() {
        # more than half of the limit
        int size = MadeLimit / 2 + 1;
        HashDataType wide = getWide("wide", size);
        QoreUnionDataType either((getRecord("first", {"a": wide}), getRecord("second", {"b": wide})));
        hash<DataTypeInfo> info = either.getInfo();
        assertEq(("first", "second"), (map $1.name, info.union_types), "the order of the alternatives");
        assertEq(size, info.union_types[0].fields.a.type.fields.size(), "the first alternative");
        assertEq(size, info.union_types[1].fields.b.type.fields.size(), "the second alternative");
        assertEq(info.union_types[0].fields.a.type, info.union_types[1].fields.b.type, "the same description");
        # types that are not the same still count each
        QoreUnionDataType different((getWide("first", size), getWide("second", size)));
        assertEq("DATA-TYPE-INFO-ERROR", getError(different), "different types");
    }

    otherFieldsTest() {
        int size = MadeLimit / 2 + 1;
        HashDataType wide = getWide("wide", size);
        HashDataType first("first");
        first.setDefaultOtherFieldType(wide);
        HashDataType second("second");
        second.setDefaultOtherFieldType(wide);
        QoreUnionDataType either((first, second));
        hash<DataTypeInfo> info = either.getInfo();
        assertEq(size, info.union_types[0].default_field_type_info.fields.size(), "the first alternative");
        assertEq(size, info.union_types[1].default_field_type_info.fields.size(), "the second alternative");

        # a union of unions: the inner ones are the same object at each place
        QoreUnionDataType inner((getWide("w1", 2000), getWide("w2", 2000)));
        QoreUnionDataType middle((inner, inner));
        QoreUnionDataType outer((middle, middle));
        info = outer.getInfo();
        foreach hash<DataTypeInfo> m in (info.union_types) {
            foreach hash<DataTypeInfo> i in (m.union_types) {
                assertEq((2000, 2000), (map $1.fields.size(), i.union_types), "each inner union is complete");
            }
        }
        # a table form is not changed: each union is a reference
        hash<DataTypeGraphInfo> graph = outer.getInfoGraph();
        assertEq(2, graph.types{graph.type.type_ref}.union_types.size(), "a type graph");
        assertEq(middle.getName(), graph.types{graph.type.type_ref}.union_types[0].name, "a type graph: the reference");
        assertNothing(graph.types{graph.type.type_ref}.union_types[0].union_types, "a type graph: not in place");
    }

    depthTest() {
        QoreUnionDataType choice((getRecord("a", {"text": AbstractDataProviderType::get("string")}),
            getRecord("b", {"number": AbstractDataProviderType::get("int")})));
        HashDataType deep = getRecord("deep", {"choice": choice});
        QoreUnionDataType root((getRecord("near", {"choice": choice}), getRecord("far", {"deep": deep}), choice));
        hash<DataTypeInfo> alone = choice.getInfo();
        assertEq(("a", "b"), (map $1.name, alone.union_types), "the union alone");
        hash<DataTypeInfo> info = root.getInfo();
        assertEq(withoutKeys(alone), withoutKeys(info.union_types[2]), "an alternative");
        assertEq(info.union_types[2], info.union_types[0].fields.choice.type, "one level below");
        assertEq(info.union_types[2], info.union_types[1].fields.deep.type.fields.choice.type, "two levels below");
    }

    cycleTest() {
        HashDataType node("node");
        QoreUnionDataType next((node, AbstractDataProviderType::get("string")));
        node.addField(new QoreDataField("next", "a field", next));
        QoreUnionDataType root((getRecord("first", {"n": node}), getRecord("second", {"n": node}), node));

        # a node is described once on each path, and the node below it is marked
        hash<DataTypeInfo> info = root.getInfo();
        foreach hash<auto> n in ((info.union_types[0].fields.n.type, info.union_types[1].fields.n.type,
                info.union_types[2])) {
            assertFalse(n.recursive, "the node is described");
            assertEq(("next",), keys n.fields, "the fields of the node");
            hash<auto> below = n.fields.next.type;
            assertEq(("node", "string"), (map $1.name, below.union_types), "the alternatives below the node");
            assertTrue(below.union_types[0].recursive, "the node below is marked");
            assertNothing(below.union_types[0].fields, "the node below has no fields");
            assertEq(n.unique_key, below.union_types[0].unique_key, "the mark refers to the node");
        }
        # the union in the cycle is the outermost type
        info = next.getInfo();
        assertFalse(info.union_types[0].recursive, "the first alternative is described");
        assertTrue(info.union_types[0].fields.next.type.union_types[0].recursive, "the node below is marked");
    }

    cycleCountTest() {
        # the union is described again at each field, as a node below it is marked, and does not count again: the
        # record, the type of its values, the union and the string are described once, and three types at each field:
        # the node, the type of its values and the marked node
        int size = (MadeLimit - 4) / 3;
        HashDataType node("node");
        QoreUnionDataType next((node, AbstractDataProviderType::get("string")));
        node.addField(new QoreDataField("next", "a field", next));
        HashDataType record("record");
        for (int i = 0; i < size; ++i) {
            record.addField(new QoreDataField("f" + i, "a field", next));
        }
        assertEq(MadeLimit, 4 + 3 * size, "the number of descriptions");
        assertEq("", getError(record), "as many descriptions as the limit allows");
        # the union is complete at the first field and at the last one
        hash<auto> fields = record.getInfo().fields;
        foreach string field in (("f0", "f" + (size - 1))) {
            list<auto> types = fields{field}.type.union_types;
            assertEq(("node", "string"), (map $1.name, types), field + ": the alternatives");
            hash<auto> below = types[0].fields.next.type;
            assertEq(("node", "string"), (map $1.name, below.union_types), field + ": the alternatives below the node");
            assertTrue(below.union_types[0].recursive, field + ": the node below is marked");
        }
        record.addField(new QoreDataField("more", "a field", new QoreDataType(StringType)));
        assertEq("DATA-TYPE-INFO-ERROR", getError(record), "one more than the limit allows");
    }

    exampleTest() {
        # a type whose own examples need few values, at the end of an alternative that needs more than 25000
        HashDataType last = getRecord("last", {"text": AbstractDataProviderType::get("string")});
        HashDataType first("first");
        for (int i = 0; i < 9; ++i) {
            first.addField(new QoreDataField("wide" + i, "a field", getWide("wide" + i, 900)));
        }
        first.addField(new QoreDataField("last", "a field", last));
        QoreUnionDataType either((first, getRecord("second", {"last": last})));
        hash<DataTypeInfo> info = either.getInfo();

        # types, fields and names are complete in both
        hash<DataTypeInfo> i = info.union_types[0];
        assertEq((map "wide" + $1, xrange(9)) + "last", keys i.fields, "the fields of the first alternative");
        for (int n = 0; n < 9; ++n) {
            assertEq(900, i.fields{"wide" + n}.type.fields.size(), "the fields of field " + n);
        }
        assertEq(("text",), keys i.fields.last.type.fields, "the last type");
        assertEq(("text",), keys info.union_types[1].fields.last.type.fields, "the last type in the second");
        # only the examples run out, and only in the first
        assertNothing(i.fields.last.type.fields.text.example_value, "no example is left in the first alternative");
        assertEq(last.getInfo().fields.text.example_value,
            info.union_types[1].fields.last.type.fields.text.example_value, "the second alternative has the example");
        assertEq(NT_STRING, info.union_types[1].fields.last.type.fields.text.example_value.typeCode(), "it is there");
    }

    hashdeclTest() {
        # two objects of the same hashdecl type
        AbstractDataProviderType a = AbstractDataProviderType::get(Type::getType(<UnionInfoAddress>{"street": "x"}));
        AbstractDataProviderType b = AbstractDataProviderType::get(Type::getType(<UnionInfoAddress>{"street": "x"}));
        assertFalse(get_object_unique_hash(a) == get_object_unique_hash(b), "two objects");
        QoreUnionDataType either((getRecord("first", {"home": a}), getRecord("second", {"work": b})));
        hash<DataTypeInfo> info = either.getInfo();
        hash<auto> home = info.union_types[0].fields.home.type;
        hash<auto> work = info.union_types[1].fields.work.type;
        assertEq(home, work, "one description");
        # in a record, the alternatives of a union share it as well
        info = getRecord("record", {"either": either}).getInfo();
        assertEq(info.fields.either.type.union_types[0].fields.home.type,
            info.fields.either.type.union_types[1].fields.work.type, "one description in a record");

        # the restored union has both alternatives in their order, and the same type in both
        info = either.getInfo();
        QoreUnionDataType restored = cast<QoreUnionDataType>(AbstractDataProviderType::get(info));
        assertEq(either.getName(), restored.getName(), "the name");
        list<AbstractDataProviderType> types = restored.getUnionTypes();
        assertEq(("first", "second"), (map $1.getName(), types), "the order");
        AbstractDataProviderType restored_home = types[0].getFields().home.getType();
        AbstractDataProviderType restored_work = types[1].getFields().work.getType();
        assertEq(get_object_unique_hash(restored_home), get_object_unique_hash(restored_work), "one type");
        foreach hash<auto> value in (({"home": {"street": "s", "number": 1}}, {"work": {"street": "s"}})) {
            assertEq(either.acceptsValue(value), restored.acceptsValue(value), "an accepted value");
        }
        foreach hash<auto> value in (({"home": {"street": 1}}, {"work": {"street": "s", "number": "x"}},
                {"other": {"street": "s"}})) {
            foreach QoreUnionDataType type in ((either, restored)) {
                bool refused = False;
                try {
                    type.acceptsValue(value);
                } catch (hash<ExceptionInfo> ex) {
                    refused = True;
                }
                assertTrue(refused, sprintf("%y is refused", value));
            }
        }
    }

    nothingKeptTest() {
        HashDataType shared = getRecord("shared", {"a": AbstractDataProviderType::get("string")});
        QoreUnionDataType either((getRecord("first", {"s": shared}), getRecord("second", {"s": shared})));
        assertEq(("a",), keys either.getInfo().union_types[1].fields.s.type.fields, "before the change");
        shared.addField(new QoreDataField("b", "a field", AbstractDataProviderType::get("string")));
        assertEq(("a", "b"), keys either.getInfo().union_types[1].fields.s.type.fields, "after the change");

        # a description that ends with an error
        QoreUnionDataType refused((getRecord("first", {"s": shared}), getWide("wide", MadeLimit)));
        assertEq("DATA-TYPE-INFO-ERROR", getError(refused), "a refused union");
        shared.addField(new QoreDataField("c", "a field", AbstractDataProviderType::get("string")));
        assertEq(("a", "b", "c"), keys either.getInfo().union_types[0].fields.s.type.fields, "after an error");
    }

    #! Checks that a type below each alternative was described by one thread
    private checkThread(int tid, hash<auto> info, string text) {
        string desc = sprintf("thread %d", tid);
        assertEq((desc, desc), (map $1.fields.s.type.desc, info.union_types), text);
    }

    threadTest() {
        ThreadType shared("shared");
        shared.addField(new QoreDataField("a", "a field", AbstractDataProviderType::get("string")));
        WaitingType first("first");
        first.addField(new QoreDataField("s", "a field", shared));
        QoreUnionDataType either((first, getRecord("second", {"s": shared})));
        Queue result();
        Counter start(1);
        int tid = background sub () {
            start.waitForZero(Guard);
            try {
                result.push({"info": either.getInfo()});
            } catch (hash<ExceptionInfo> ex) {
                result.push({"err": ex.err});
            }
        }();
        first.waiting_tid = tid;
        start.dec();
        # the other thread has described the first alternative
        assertEq(0, first.reached.waitForZero(Guard), "the other thread waits");
        checkThread(gettid(), either.getInfo(), "this thread");
        first.released.dec();
        hash<auto> other = result.get(Guard);
        assertNothing(other.err, "no error");
        checkThread(tid, other.info, "the other thread");
    }
}
