# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# getInfo() and getInputInfo() describe a type as a tree, in which a type is described again at each place that refers
# to it.  The number of the type descriptions that are made for one description has a limit; getInfoGraph() describes
# each type once and has none.  An answer with several types has a shortened description of a type above the limit.

#! The most descriptions of types that are made for one description, as documented for getInfo()
const MadeLimit = 10000;

#! The most fields with types of their own that a record can have within the limit
/** The record itself and the type of its values are described as well
*/
const MaxFields = MadeLimit - 2;

#! The longest time to wait for a thread, in milliseconds
const Guard = 120000;

#! A type that ends its thread's description: the first description of it cancels the thread
class CancellingType inherits HashDataType {
    public {
        #! The number of descriptions made of any type of this class
        Counter described();
    }

    constructor(string name, Counter described) : HashDataType(name) {
        self.described = described;
    }

    hash<DataTypeInfo> getInfo(*bool simple) {
        hash<DataTypeInfo> rv = HashDataType::getInfo(simple);
        described.inc();
        if (described.getCount() == 1) {
            int tid = gettid();
            Counter done(1);
            background sub () {
                on_exit done.dec();
                cancel_thread(tid);
            }();
            # the thread is cancelled when this returns
            defer_thread_cancel(sub () { done.waitForZero(); });
        }
        return rv;
    }
}

/** Each TypeInfoLimit-<part>.qtest runs a part of the cases (see addPartCase())
*/
class TypeInfoLimitBase inherits QUnit::Test {
    private {
        #! The part of the cases that this test runs
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "a description within the limit is complete", \withinTest());
        addPartCase(2, "too many descriptions of types are refused", \madeTest());
        addPartCase(1, "a type that is used at many places counts once", \sharedTest());
        addPartCase(3, "a record with more fields of one type than the limit", \oneTypeTest());
        addPartCase(4, "the error names the type that is described", \errorTest());
        addPartCase(5, "the text of an error in a description", \errorTextTest());
        addPartCase(6, "the alternatives of a union and the type of other fields count", \partsTest());
        addPartCase(3, "a type is described after a refused description", \countTest());
        addPartCase(7, "an answer with a type above the limit has all others", \answerTest());
        addPartCase(9, "the types of expressions, events and messages in an answer", \answerMembersTest());
        addPartCase(8, "the types of one answer share a number of descriptions", \answerShareTest());
        addPartCase(4, "any other error ends an answer", \answerErrorTest());
        addPartCase(5, "a type graph has no limit", \graphTest());
        addPartCase(4, "a description can be cancelled at each alternative", \cancelTest());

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
            # a string type describes no other type
            rv.addField(new QoreDataField("f" + i, "a field", new QoreDataType(StringType)));
        }
        return rv;
    }

    #! A record with the given number of fields of one type
    private static HashDataType getShared(string name, int size, AbstractDataProviderType type) {
        HashDataType rv(name);
        for (int i = 0; i < size; ++i) {
            rv.addField(new QoreDataField("f" + i, "a field", type));
        }
        return rv;
    }

    #! Checks that a call is refused and that the error names the type, the limit and the way out
    private checkRefused(string name, int limit, code call, string text) {
        try {
            call();
            fail(text + ": not refused");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("DATA-TYPE-INFO-ERROR", ex.err, text);
            string start = sprintf("type %y ", name);
            assertEq(start, ex.desc.substr(0, start.length()), text + ": the type");
            assertRegex(sprintf(" %d ", limit), ex.desc, text + ": the limit");
            assertRegex("getInfoGraph\\(\\)", ex.desc, text + ": the way out");
            assertNRegex("while reading", ex.desc, text + ": nothing is added below the type");
        }
    }

    withinTest() {
        HashDataType wide = getWide("wide", MaxFields);
        # each description has a count of its own
        assertEq(MaxFields, wide.getInfo().fields.size(), "getInfo()");
        assertEq(MaxFields, wide.getInputInfo().fields.size(), "getInputInfo()");
    }

    madeTest() {
        # one more than fits
        HashDataType wide = getWide("wide", MaxFields + 1);
        checkRefused("wide", MadeLimit, sub () { wide.getInfo(); }, "getInfo()");
        # an input description does not have the type of the values
        wide.addField(new QoreDataField("last", "a field", new QoreDataType(StringType)));
        checkRefused("wide", MadeLimit, sub () { wide.getInputInfo(); }, "getInputInfo()");
    }

    sharedTest() {
        # three types are described; the record has 200 times 200 places
        HashDataType shared = getShared("shared", 200, getShared("inner", 200,
            AbstractDataProviderType::get("string")));
        assertEq(200, shared.getInfo().fields.f199.type.fields.size(), "getInfo()");
        assertEq(200, shared.getInputInfo().fields.f199.type.fields.size(), "getInputInfo()");
    }

    oneTypeTest() {
        # two types and the type of the values are described; every further field takes the type from the memo
        HashDataType record = getShared("record", MadeLimit + 1, AbstractDataProviderType::get("string"));
        hash<DataTypeInfo> info = record.getInfo();
        assertEq(MadeLimit + 1, info.fields.size(), "getInfo()");
        string last = "f" + MadeLimit;
        assertEq("string", info.fields{last}.type.name, "getInfo(): the type of the last field");
        hash<auto> data = DataProvider::getInfoAsData({"events": {"changed": {"type": record}}}, True);
        assertEq("record", data.events.changed.type, "getInfoAsData()");
        assertEq(MadeLimit + 1, data.events.changed.type_info.fields.size(), "getInfoAsData(): the fields");
        assertEq("string", data.events.changed.type_info.fields{last}.type.name,
            "getInfoAsData(): the type of the last field");
    }

    errorTest() {
        # the limit is reached below the inner record, whose name is not that of the type described
        HashDataType inner = getWide("inner", MadeLimit);
        HashDataType outer("outer");
        outer.addField(new QoreDataField("in", "a field", new ListDataType(inner)));
        checkRefused("outer", MadeLimit, sub () { outer.getInfo(); }, "a record");
        AbstractDataField field = new QoreDataField("in", "a field", outer);
        checkRefused("outer", MadeLimit, sub () { field.getInfo(); }, "a field");
        # any other error still says where it was raised
        HashDataType bad("bad");
        bad.addField(new BadField());
        try {
            bad.getInfo();
            fail("no error");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("BAD-FIELD", ex.err);
            assertRegex("while reading type \"bad\"", ex.desc);
        }
    }

    #! Returns the description of the error of a type whose field cannot be described
    private auto getReadError(string type_name, string field_name, string err, auto desc) {
        # with a display name, as none can be made from a name that is not valid in its encoding
        HashDataType type(type_name, NOTHING, NOTHING, NOTHING, <NameDescInfo>{
            "name": type_name,
            "display_name": "Test",
            "desc": "a record",
        });
        type.addField(new BadField(field_name, err, {"desc": desc}));
        try {
            type.getInfo();
        } catch (hash<ExceptionInfo> ex) {
            assertEq(err, ex.err);
            return ex.desc;
        }
        fail("no error");
    }

    errorTextTest() {
        # a description that is no string keeps its content
        auto desc = getReadError("record", "bad", "BAD-FIELD", {"code": 5});
        string start = sprintf("%y (while reading field \"string\" \"bad\")", {"code": 5});
        assertEq(start, desc.substr(0, start.length()), "a hash");
        desc = getReadError("record", "bad", "BAD-FIELD", NOTHING);
        start = "the field cannot be described (while reading field \"string\" \"bad\")";
        assertEq(start, desc.substr(0, start.length()), "no description");

        # names that are not valid in their encoding are not written
        string invalid = binary_to_string(<61ff62>, "UTF-8");
        desc = getReadError(invalid, invalid, "BAD-FIELD", "not described");
        start = "not described (while reading field \"string\" a name that is not valid in its encoding)";
        assertEq(start, desc.substr(0, start.length()), "the name of the field");
        assertRegex("while reading type a name that is not valid in its encoding", desc, "the name of the type");
        assertTrue(desc.isEncodingValid(), "the text is valid");

        # the error of the limit, for a record whose name is not valid
        HashDataType wide(binary_to_string(<610062>, "UTF-16LE"), NOTHING, NOTHING, NOTHING, <NameDescInfo>{
            "name": "wide",
            "display_name": "Test",
            "desc": "a record",
        });
        for (int i = 0; i < MadeLimit; ++i) {
            wide.addField(new QoreDataField("f" + i, "a field", new QoreDataType(StringType)));
        }
        try {
            wide.getInfo();
            fail("a record above the limit is not refused");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("DATA-TYPE-INFO-ERROR", ex.err, "a record above the limit");
            assertRegex("^type a name that is not valid in its encoding needs more than ", ex.desc,
                "the name of the record");
        }

        # a description that cannot be written as valid text is raised as it is
        assertEq(invalid, getReadError("record", "bad", "BAD-FIELD", invalid), "an invalid description");

        # the denial of a sandbox or policy is raised as it is; the test raises it itself, no sandbox is involved
        assertEq("not allowed", getReadError("record", "bad", "PERMISSION-DENIED", "not allowed"), "a denial");
        assertEq({"code": 5}, getReadError("record", "bad", "PERMISSION-DENIED", {"code": 5}),
            "a denial whose description is a hash");
    }

    partsTest() {
        # each part alone is within the limit
        int half = MadeLimit / 2 + 1;
        QoreUnionDataType either((getWide("first", half), getWide("second", half)));
        checkRefused(either.getName(), MadeLimit, sub () { either.getInfo(); }, "a union");
        HashDataType other("other");
        other.setDefaultOtherFieldType(getWide("rest", MadeLimit));
        checkRefused("other", MadeLimit, sub () { other.getInfo(); }, "the type of other fields");
    }

    countTest() {
        HashDataType half = getWide("half", MadeLimit / 2 + 1);
        # a union describes its alternatives itself
        QoreUnionDataType either((getWide("refused", MadeLimit), new QoreDataType(StringType)));
        checkRefused(either.getName(), MadeLimit, sub () { either.getInfo(); }, "a refused union");
        assertEq(MadeLimit / 2 + 1, half.getInfo().fields.size(), "after a refused description");
    }

    #! Returns the type information of an option of an answer
    /** An option can have several types; those of the tests have one
    */
    private auto getOptionType(hash<auto> data, string name) {
        auto info = data.constructor_options{name}.type_info;
        return info.typeCode() == NT_LIST ? info[0] : info;
    }

    #! Checks that a description is the complete one of a record
    /** The type of the record's values is made again for each description, so it has another key each time
    */
    private checkComplete(hash<auto> expected, auto info, string text) {
        assertNothing(info.shortened, text + ": no mark");
        # the key is left out below, so it must be there
        foreach auto key in (expected.element_type.unique_key, info.element_type.unique_key) {
            assertEq(NT_STRING, key.typeCode(), text + ": the values have a key");
            assertGt(0, key.size(), text + ": the key of the values");
        }
        assertEq(expected.element_type - "unique_key", info.element_type - "unique_key", text + ": the values");
        assertEq(expected - "element_type", info - "element_type", text);
    }

    #! Checks that a description is marked as shortened and does not say what the type is made of
    private checkShortened(string name, auto info, string text) {
        assertEq(NT_HASH, info.typeCode(), text + ": there is a description");
        assertTrue(info.shortened, text + ": it is marked");
        assertEq(name, info.name, text + ": the name");
        assertEq("hash", info.base_type, text + ": the base type");
        assertNothing(info.fields, text + ": no fields");
    }

    answerTest() {
        hash<auto> tags = {"client_only": True};
        HashDataType large("large", NOTHING, tags);
        for (int i = 0; i < MadeLimit; ++i) {
            large.addField(new QoreDataField("f" + i, "a field", new QoreDataType(StringType)));
        }
        checkRefused("large", MadeLimit, sub () { large.getInfo(); }, "the type alone");

        HashDataType small = getWide("small", 5);
        hash<DataTypeInfo> complete = small.getInfo();
        assertNothing(complete.shortened, "a complete description has no mark");

        # the same type before and after the one that is above the limit
        hash<auto> options = {
            "before": {"type": small, "desc": "an option"},
            "large": {"type": large, "desc": "an option"},
            "after": {"type": small, "desc": "an option"},
        };
        hash<auto> data = DataProvider::getInfoAsData({"constructor_options": options}, True);
        assertEq(("before", "large", "after"), keys data.constructor_options, "all options are there");
        foreach string name in ("before", "after") {
            checkComplete(complete, getOptionType(data, name), name + ": the description is complete");
        }
        auto info = getOptionType(data, "large");
        checkShortened("large", info, "the large type");
        assertEq(tags, info.tags, "the large type: the tags");

        # an option with several types has a description of each
        data = DataProvider::getInfoAsData({
            "constructor_options": {"both": {"type": (large, small), "desc": "an option"}},
        }, True);
        assertEq(2, data.constructor_options.both.type_info.size(), "several types");
        checkShortened("large", data.constructor_options.both.type_info[0], "several types: the first");
        checkComplete(complete, data.constructor_options.both.type_info[1], "several types: the second is complete");

        # without type information there are only names, and nothing is described
        data = DataProvider::getInfoAsData({"constructor_options": options});
        foreach string name in (keys options) {
            assertEq(name == "large" ? "large" : "small",
                (data.constructor_options{name}.type.typeCode() == NT_LIST
                    ? data.constructor_options{name}.type[0]
                    : data.constructor_options{name}.type), name + ": the name of the type");
            assertFalse(data.constructor_options{name}.hasKey("type_info"), name + ": no type information");
        }
    }

    answerMembersTest() {
        HashDataType large = getWide("large", MadeLimit);
        AbstractDataProviderType str = AbstractDataProviderType::get("string");
        foreach string member in ("events", "messages") {
            hash<auto> info = {};
            info{member} = {
                "large": {"type": large, "desc": "a message"},
                "string": {"type": str, "desc": "a message"},
            };
            hash<auto> data = DataProvider::getInfoAsData(info, True);
            checkShortened("large", data{member}.large.type_info, member);
            assertEq(str.getInfo(), data{member}."string".type_info, member + ": the other type is complete");
        }

        # both kinds of types of an expression
        hash<auto> data = DataProvider::getInfoAsData({
            "expressions": {
                "test": {
                    "args": (
                        <DataProviderSignatureTypeInfo>{"type": large, "type_code": ST_Field},
                        <DataProviderSignatureTypeInfo>{"type": str, "type_code": ST_Value},
                    ),
                    "return_type": str,
                },
                "large": {
                    "args": (<DataProviderSignatureTypeInfo>{"type": str, "type_code": ST_Value},),
                    "return_type": large,
                },
            },
        }, True);
        checkShortened("large", data.expressions.test.arg_type_info[0].type, "an argument");
        assertEq(str.getInfo(), data.expressions.test.arg_type_info[1].type, "the other argument is complete");
        assertEq(str.getInfo(), data.expressions.test.return_type_info, "the return type is complete");
        checkShortened("large", data.expressions.large.return_type_info, "a return type");
    }

    answerShareTest() {
        # a type can have half of the descriptions that are left: 10000 for the first one, and about 5500 for the
        # second one after the first one has taken 9002
        HashDataType first = getWide("first", 9000);
        HashDataType second = getWide("second", 9000);
        HashDataType third = getWide("third", 100);
        hash<auto> data = DataProvider::getInfoAsData({
            "constructor_options": {
                "first": {"type": first, "desc": "an option"},
                "second": {"type": second, "desc": "an option"},
                "third": {"type": third, "desc": "an option"},
            },
        }, True);
        assertEq(9000, getOptionType(data, "first").fields.size(), "the first type is complete");
        checkShortened("second", getOptionType(data, "second"), "the second type");
        assertEq(100, getOptionType(data, "third").fields.size(), "the third type is complete");
        # alone, the second type is complete
        assertEq(9000, second.getInfo().fields.size(), "getInfo()");
        # each answer has a number of its own
        data = DataProvider::getInfoAsData({
            "constructor_options": {"second": {"type": second, "desc": "an option"}},
        }, True);
        assertEq(9000, getOptionType(data, "second").fields.size(), "the second type in an answer of its own");
    }

    answerErrorTest() {
        # the test raises the errors itself, no sandbox is involved
        foreach string err in ("BAD-FIELD", "PERMISSION-DENIED") {
            HashDataType bad("bad");
            bad.addField(new BadField("bad", err));
            try {
                DataProvider::getInfoAsData({"constructor_options": {"bad": {"type": bad, "desc": "an option"}}},
                    True);
                fail(err + ": not raised");
            } catch (hash<ExceptionInfo> ex) {
                assertEq(err, ex.err);
            }
        }
    }

    graphTest() {
        HashDataType wide = getWide("wide", MadeLimit);
        hash<DataTypeGraphInfo> graph = wide.getInfoGraph();
        assertEq(MadeLimit, graph.types{graph.type.type_ref}.fields.size());
    }

    cancelTest() {
        Counter described();
        QoreUnionDataType either((new CancellingType("a", described), new CancellingType("b", described),
            new CancellingType("c", described)));
        Queue result();
        background sub () {
            try {
                either.getInfo();
                result.push("complete");
            } catch (hash<ExceptionInfo> ex) {
                result.push(ex.err);
            }
        }();
        assertEq("THREAD-CANCELLED", result.get(Guard), "the description ends");
        assertEq(1, described.getCount(), "no alternative is described after the cancellation");
        assertEq(3, either.getInfo().union_types.size(), "the type can be described afterwards");
    }
}

#! A field that cannot be described
class BadField inherits QoreDataField {
    private {
        string err;
        hash<auto> info;
    }

    #! The description is given in a hash, so that an error without one can be raised as well
    constructor(string name = "bad", string err = "BAD-FIELD",
            hash<auto> info = {"desc": "this field cannot be described"})
            : QoreDataField(name, "a field", AbstractDataProviderType::get(StringType)) {
        self.err = err;
        self.info = info;
    }

    hash<DataFieldInfo> getLocalInfo() {
        throw err, info.desc;
    }
}
