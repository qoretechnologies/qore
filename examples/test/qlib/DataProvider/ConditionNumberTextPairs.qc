# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The ConditionNumberTextPairs-<n>.qtest tests run one part of the cases each, as together they take more than two
# minutes, and together they run every case (see addPartCase()).  The tests load the modules and define NoDataframe if
# there is no dataframe module.

#! A provider that compares the condition of updates and deletes with one record
class OneRecordProvider inherits AbstractDataProvider {
    public {
        hash<auto> row;

        const Info = <DataProviderInfo>{
            "type": "OneRecordProvider",
            "has_record": True,
            "supports_read": True,
            "supports_update": True,
            "supports_delete": True,
        };

        const Fields = {
            "any": new QoreDataField("any", "a field without a type", AbstractDataProviderType::get(AutoType)),
            "ref": new QoreDataField("ref", "a text field that accepts numbers",
                AbstractDataProviderType::get(SoftStringOrNothingType)),
        };
    }

    constructor(hash<auto> row) {
        self.row = row;
    }

    string getName() {
        return "one-record";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return Info;
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return Fields;
    }

    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        return change(where_cond);
    }

    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        return change(where_cond);
    }

    private int change(*hash<auto> where_cond) {
        *DataProviderCondition cond = DataProviderCondition::prepare(where_cond, Fields);
        return !cond || cond.fits(row) ? 1 : 0;
    }
}

class ConditionNumberTextPairsBase inherits QUnit::Test {
    private {
        #! The part of the cases that is run
        int part;

        #! A number, a text, and the order of the number to the text, by hand; without an order, the text is no number
        /** Every check below uses this list, so that no way to evaluate a condition can treat a pair in its own way
        */
        const Pairs = (
            # integers
            {"n": 5, "text": "5", "order": 0},
            {"n": 5, "text": "5.0", "order": 0},
            {"n": 5, "text": "+5", "order": 0},
            {"n": 5, "text": "05", "order": 0},
            {"n": 5, "text": "5.", "order": 0},
            {"n": 5, "text": "5e0", "order": 0},
            {"n": 5, "text": "5.0000000000000000", "order": 0},
            {"n": 5, "text": "5.5", "order": -1},
            {"n": 6, "text": "5.5", "order": 1},
            {"n": 0, "text": "-0.0", "order": 0},
            {"n": 0, "text": ".5", "order": -1},
            {"n": -5, "text": "-5", "order": 0},
            {"n": -5, "text": "-5.5", "order": 1},
            {"n": -6, "text": "-5.5", "order": -1},
            {"n": 9, "text": "10", "order": -1},
            {"n": 10, "text": "9", "order": 1},
            {"n": -10, "text": "-9", "order": -1},
            # integers that a float does not hold
            {"n": 9007199254740993, "text": "9007199254740993", "order": 0},
            {"n": 9007199254740993, "text": "9007199254740992", "order": 1},
            {"n": 9007199254740993, "text": "9007199254740993.5", "order": -1},
            {"n": 9007199254740993, "text": "5", "order": 1},
            {"n": -9007199254740993, "text": "-9007199254740992", "order": -1},
            {"n": 999999999999999, "text": "999999999999999", "order": 0},
            {"n": 99999999999999, "text": "99999999999999.5", "order": -1},
            # decimal numbers
            {"n": 5n, "text": "5", "order": 0},
            {"n": 5n, "text": "5.0", "order": 0},
            {"n": 0.3n, "text": "0.3", "order": 0},
            {"n": 0.3n, "text": "0.30", "order": 0},
            {"n": 0.3n, "text": ".3", "order": 0},
            {"n": -0.5n, "text": "-0.50", "order": 0},
            {"n": -0.5n, "text": "-0.6", "order": 1},
            {"n": 9n, "text": "10", "order": -1},
            {"n": 10.5n, "text": "9", "order": 1},
            {"n": 9007199254740993n, "text": "9007199254740992", "order": 1},
            # digits that the text of the number does not have
            {"n": 5.00000000000000001n, "text": "5", "order": 1},
            {"n": 0.1000000000000000000000000001n, "text": "0.1", "order": 1},
            # floats
            {"n": 5.0, "text": "5", "order": 0},
            {"n": 5.0, "text": "5.0", "order": 0},
            {"n": 0.3, "text": "0.30", "order": 0},
            {"n": 0.30000000000000004, "text": "0.3", "order": 1},
            {"n": 9.5, "text": "10", "order": -1},
            {"n": -5.0, "text": "-5.5", "order": 1},
            {"n": -5.5, "text": "-5", "order": -1},
            # text that is not a number
            {"n": 5, "text": "abc"}, {"n": 5, "text": " 5"}, {"n": 5, "text": "5 "}, {"n": 0, "text": ""},
            {"n": 0, "text": "abc"}, {"n": 5, "text": "5x"}, {"n": 5n, "text": " 5"}, {"n": 0n, "text": ""},
            {"n": 5.0, "text": " 5"}, {"n": 0.0, "text": "abc"}, {"n": 0.0, "text": ""},
        );
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "searches", \searchTest());
        addPartCase(1, "updates and deletes", \updateTest());
        addPartCase(1, "a calculated decimal number", \calculatedTest());
        addPartCase(1, "template callbacks", \callbackTest());
        addPartCase(1, "text with an invalid encoding", \invalidTextTest());
        addPartCase(1, "blocks of columns", \blockTest());
        addPartCase(2, "columns with all kinds of text", \textColumnTest());
        addPartCase(3, "each text alone and beside other texts", \eachTextTest());
        addPartCase(4, "columns of short numbers", \shortNumbersTest());
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns each pair twice: the text as the value of the condition and as the value of the record
    private list<hash<auto>> getSides() {
        list<hash<auto>> rv = ();
        foreach hash<auto> i in (Pairs) {
            push rv, {"val": i.n, "arg": i.text, "order": i.order};
            push rv, {"val": i.text, "arg": i.n, "order": exists i.order ? -i.order : NOTHING};
        }
        return rv;
    }

    #! Returns the operators with the results for the given order
    /** Without an order, only the results of a comparison for equality are given
    */
    private hash<auto> getExpected(*int order) {
        hash<auto> rv = {"==": False, "!=": True, "in": False, "not ==": True, "not in": True};
        if (exists order) {
            rv = {
                "==": !order, "!=": order != 0, "in": !order, "not ==": order != 0, "not in": order != 0,
                "<": order < 0, "<=": order <= 0, ">": order > 0, ">=": order >= 0, "between": !order,
                "not <": order >= 0,
            };
        }
        return rv;
    }

    private hash<auto> getCondition(string op, auto arg) {
        switch (op) {
            case "not ==": return dp_op_not(dp_op_eq(arg));
            case "not <": return dp_op_not(dp_op_lt(arg));
            case "in": return dp_op_in(77, arg);
            case "not in": return dp_op_not(dp_op_in(77, arg));
            case "between": return dp_op_between(arg, arg);
        }
        return dp_make_op(op, arg);
    }

    private hash<DataProviderExpression> getExpression(string op, string field, auto arg) {
        hash<DataProviderFieldReference> ref = <DataProviderFieldReference>{"field": field};
        switch (op) {
            case "not ==":
            case "not <":
                return <DataProviderExpression>{
                    "exp": DP_SEARCH_OP_NOT,
                    "args": (getExpression(op.substr(4), field, arg),),
                };
            case "in": return <DataProviderExpression>{"exp": DP_SEARCH_OP_IN, "args": (ref, (77, arg))};
            case "not in": return <DataProviderExpression>{"exp": DP_OP_NOT_IN, "args": (ref, (77, arg))};
            case "between": return <DataProviderExpression>{"exp": DP_SEARCH_OP_BETWEEN, "args": (ref, arg, arg)};
        }
        return <DataProviderExpression>{"exp": op, "args": (ref, arg)};
    }

    searchTest() {
        foreach hash<auto> i in (getSides()) {
            hash<auto> rec = {"any": i.val};
            foreach hash<auto> e in (getExpected(i.order).pairIterator()) {
                string label = sprintf("%y %s %y: ", i.val, e.key, i.arg);
                hash<auto> cond = {"any": getCondition(e.key, i.arg)};
                hash<DataProviderExpression> exp = getExpression(e.key, "any", i.arg);
                assertEq(e.value, AbstractDataProviderRecordIterator::matchGeneric(rec, cond), label + "record");
                assertEq(e.value, AbstractDataProvider::evalGenericCondition(rec, exp), label + "expression");
                # an iterator converts the text once
                assertEq(e.value, new DefaultRecordIterator((rec,).iterator(), cond).next(), label + "iterator");
                assertEq(e.value, new DefaultRecordIterator((rec,).iterator(), exp).next(),
                    label + "iterator, expression");
                # a number in JSON can have another type than the one of the pair
                if (i.arg.typeCode() == NT_STRING) {
                    QoreFilterRecordsProcessor filter({"where_cond": DataProvider::serializeExpressionToJson(exp)});
                    int found = 0;
                    filter.submit(sub (auto r) { ++found; }, rec);
                    filter.flush(sub (auto r) { ++found; });
                    assertEq(e.value ? 1 : 0, found, label + "filter processor");
                }
            }
            bool equal = exists i.order && !i.order;
            string label = sprintf("%y, %y: ", i.val, i.arg);
            # without an operator
            assertEq(equal, AbstractDataProviderRecordIterator::matchGeneric(rec, {"any": i.arg}), label + "value");
            assertEq(equal, new DefaultRecordIterator((rec,).iterator(), {"any": i.arg}).next(),
                label + "value, iterator");
            # nullif gives no value for equal values
            hash<DataProviderExpression> nullif = getExpression(DP_FUNC_NULLIF, "any", i.arg);
            auto value = AbstractDataProvider::evalGenericExpressionValue(rec, nullif);
            assertEq(equal ? NOTHING : i.val, value, label + "nullif");
            assertEq(equal, new DefaultRecordIterator((rec,).iterator(),
                <DataProviderExpression>{"exp": "==", "args": (nullif, NOTHING)}).next(),
                label + "nullif in a condition");
        }
    }

    #! Returns the number of records changed, or "refused"
    private auto change(code c) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "WHERE-ERROR" && ex.desc !~ /^WHERE-ERROR/) {
                rethrow;
            }
            return "refused";
        }
    }

    #! An update and a delete change the record that a search with the same condition finds
    updateTest() {
        foreach hash<auto> i in (getSides()) {
            # the text field holds text only
            foreach string field in (i.val.typeCode() == NT_STRING ? ("any", "ref") : ("any",)) {
                OneRecordProvider p({(field): i.val});
                foreach string op in (keys getExpected(0)) {
                    hash<auto> cond = {(field): getCondition(op, i.arg)};
                    string label = sprintf("%s: %y %s %y: ", field, i.val, op, i.arg);
                    int found = AbstractDataProviderRecordIterator::matchGeneric(p.row, cond) ? 1 : 0;
                    auto updated = change(auto sub () { return p.updateRecords({"any": 1}, cond); });
                    auto deleted = change(auto sub () { return p.deleteRecords(cond); });
                    assertEq(updated, deleted, label + "update and delete");
                    *bool expected = getExpected(i.order){op};
                    if (exists i.order) {
                        assertEq(expected ? 1 : 0, updated, label + "update");
                        assertEq(found, updated, label + "search and update");
                    } else if (exists expected && field == "ref") {
                        # text is another value than a number
                        assertEq(expected ? 1 : 0, updated, label + "update");
                    } else if (!exists expected) {
                        # text that is not a number has no order to one
                        assertEq("refused", updated, label + "update");
                    } else {
                        assertTrue(updated === "refused" || updated === found, label + "update refused or as found");
                    }
                }
            }
        }
    }

    #! A calculated number is compared by its exact value, which its text does not show
    calculatedTest() {
        number val = 1.1n - 1;
        hash<auto> rec = {"any": val};
        OneRecordProvider p(rec);
        foreach string op in (keys getExpected(0)) {
            hash<auto> cond = {"any": getCondition(op, "0.1")};
            int found = AbstractDataProviderRecordIterator::matchGeneric(rec, cond) ? 1 : 0;
            assertEq(found, p.updateRecords({"any": 1}, cond), "update " + op);
            assertEq(found, p.deleteRecords(cond), "delete " + op);
        }
        assertEq(val == 0.1n, AbstractDataProviderRecordIterator::matchGeneric(rec, {"any": dp_op_eq("0.1")}));
        assertTrue(AbstractDataProviderRecordIterator::matchGeneric(rec, {"any": dp_op_between("0.0999", "0.1001")}));
    }

    #! The numbers of the texts are not given to a template callback, and a template can give a text
    callbackTest() {
        AbstractDataProvider::clearTemplateCallbacks();
        on_exit AbstractDataProvider::clearTemplateCallbacks();
        hash<DataProviderTemplateReference> ref = <DataProviderTemplateReference>{
            "tmpl_context": "static", "tmpl_value": "v", "raw": "$static:v",
        };
        foreach auto tc in ((NOTHING, {"key": 1})) {
            foreach hash<auto> cond in (({"any": dp_op_eq(ref), "ref": "7"}, <DataProviderExpression>{
                "exp": DP_OP_AND,
                "args": (getExpression("==", "any", ref), getExpression("==", "ref", "7")),
            })) {
                list<auto> contexts = ();
                AbstractDataProvider::clearTemplateCallbacks();
                AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> given) {
                    push contexts, given;
                    return "5.0";
                });
                DefaultRecordIterator i(({"any": 5, "ref": 7},).iterator(), cond, NOTHING, NOTHING, NOTHING, tc);
                assertTrue(i.next());
                assertEq((tc,), contexts);
            }
        }
    }

    #! Text with an invalid encoding is compared with other text; looking for a number in it raises no error
    invalidTextTest() {
        foreach string text in ((binary_to_string(<ff65>, "UTF-8"), binary_to_string(<31ff6535>, "UTF-8"))) {
            hash<auto> rec = {"any": text};
            foreach hash<auto> i in (({"op": "==", "arg": text}, {"op": "!=", "arg": "other"})) {
                string label = sprintf("text %d %s: ", text.size(), i.op);
                assertTrue(new DefaultRecordIterator((rec,).iterator(), {"any": getCondition(i.op, i.arg)}).next(),
                    label + "operator");
                assertTrue(new DefaultRecordIterator((rec,).iterator(), getExpression(i.op, "any", i.arg)).next(),
                    label + "expression");
            }
        }
    }

%ifdef NoDataframe
    blockTest() {
        testSkip("no dataframe module");
    }

    textColumnTest() {
        testSkip("no dataframe module");
    }

    eachTextTest() {
        testSkip("no dataframe module");
    }

    shortNumbersTest() {
        testSkip("no dataframe module");
    }
%else
    #! A block of columns gives the result of a single record
    blockTest() {
        foreach hash<auto> i in (getSides()) {
            # a DataFrame can hold decimal numbers as floats
            if (i.val.typeCode() == NT_NUMBER) {
                continue;
            }
            DataFrame::DataFrame df({"id": (1,), "any": (i.val,)});
            auto records = df.toColumnarResult();
            foreach hash<auto> e in (getExpected(i.order).pairIterator()) {
                string label = sprintf("%y %s %y: ", i.val, e.key, i.arg);
                hash<DataProviderExpression> exp = getExpression(e.key, "any", i.arg);
                assertEq(e.value ? 1 : 0, ColumnarExpressionFilter::filterDataFrame(df, exp).toRecords().size(),
                    label + "DataFrame");
                auto found = ColumnarExpressionFilter::filterBufferColumns(records, exp);
                assertEq(e.value ? 1 : 0, found.getColumn("id").size(), label + "columns");
            }
        }
    }

    #! Checks that both kinds of blocks give the rows that single records give
    private checkBlocks(DataFrame::DataFrame df, list<hash<auto>> rows, hash<DataProviderExpression> exp,
            string label) {
        list<int> expected = map $1.id, rows, AbstractDataProvider::evalGenericCondition($1, exp);
        assertEq(expected, (map int($1.id), ColumnarExpressionFilter::filterDataFrame(df, exp).toRecords()) ?? (),
            label + "DataFrame");
        auto found = ColumnarExpressionFilter::filterBufferColumns(df.toColumnarResult(), exp).getColumn("id");
        assertEq(expected, (map int($1), found.typeCode() == NT_LIST ? found : found.toList()) ?? (),
            label + "columns");
    }

    #! Checks a column with each operator and number, with the number on the right and on the left
    private checkColumn(list<auto> column, list<auto> values, string label) {
        list<hash<auto>> rows = map ("id": $#, "any": $1), column;
        DataFrame::DataFrame df({"id": (map $1.id, rows), "any": column});
        hash<DataProviderFieldReference> ref = <DataProviderFieldReference>{"field": "any"};
        foreach auto value in (values) {
            foreach string op in ("==", "!=", "<", "<=", ">", ">=") {
                checkBlocks(df, rows, <DataProviderExpression>{"exp": op, "args": (ref, value)},
                    sprintf("%s%s %y: ", label, op, value));
                checkBlocks(df, rows, <DataProviderExpression>{"exp": op, "args": (value, ref)},
                    sprintf("%s%y %s: ", label, value, op));
            }
        }
    }

    #! Returns texts of all kinds
    private list<string> getTexts() {
        list<string> texts = map $1.text, Pairs;
        texts += (
            # numbers in short form, with up to 15 characters, and with one more
            "5", "-5", "+.5", "-.5", "7.", "0", "-0", "123456789012345", "999999999999999", "0.1234567890123",
            "99999999999999.", "1234567890123456", "9007199254740991", "9007199254740992", "0.12345678901234",
            "12345678901234567", "281474976710655", "281474976710656", "281474976710657",
            # leading zeros in 15 and in 16 characters
            "000000000000005", "0000000000000005", "-00000000000005", "-000000000000005", "00.5",
            # exponents, and numbers that no float or no number holds
            "5e0", "5E0", "1e3", "50e-1", "1e400", "-1e400", "1e-400", "1e999999999999", "-1e999999999999",
            "1e-999999999999",
            # white space and other text
            " 5", "5 ", "5\n", "\n5", "5\t", " 5.0000000000000000", "+", "-", ".", "", "+-5", "5.5.5", "0x5",
            "0x10", "5,5",
            # two numbers in one text
            "5\n6", "\n",
            "nan", "NaN", "inf", "-inf", "true",
            # text with an invalid encoding
            binary_to_string(<ff65>, "UTF-8"), binary_to_string(<31ff6535>, "UTF-8"),
        );
        return texts;
    }

    #! Returns the numbers that the texts are compared with
    private list<auto> getValues() {
        return (0, 5, -5, 281474976710656, 9007199254740991, 9007199254740992, 9007199254740993,
            -9007199254740992, 9223372036854775807, 0.0, 5.0, 0.1, 0.1234567890123, 5.5, 1e15, 1e16, 1e300,
            @inf@, -@inf@, @nan@);
    }

    #! Texts of all kinds in one column are compared with a number as in single records
    /** The texts that are numbers in short form are compared in another way than the other ones
    */
    textColumnTest() {
        list<string> texts = getTexts();
        list<auto> values = getValues();

        hash<auto> columns = {
            "all": texts,
            "with a missing value": ("5", NOTHING) + texts,
            # only one text is no number in short form
            "one exponent": ("4", "5", "5.0", "5e0", "6"),
            "one long text": ("4", "5", "5.0", "5.00000000000000", "6"),
            "one other text": ("4", "5", "5.0", "abc", "6"),
        };
        foreach hash<auto> i in (columns.pairIterator()) {
            list<auto> column = i.value;
            list<hash<auto>> rows = map ("id": $#, "any": $1), column;
            DataFrame::DataFrame df({"id": (map $1.id, rows), "any": column});
            foreach auto value in (values) {
                foreach string op in ("==", "!=", "<", "<=", ">", ">=", "between", "in", "not in", "not ==") {
                    checkBlocks(df, rows, getExpression(op, "any", value),
                        sprintf("%s: %s %y: ", i.key, op, value));
                }
            }
        }

        # calculated texts; if the first one is missing, each is compared on its own
        list<auto> valid = map $1, texts, $1.isEncodingValid();
        columns = {
            "trim": valid,
            "trim, with a missing value": ("5", NOTHING) + valid,
            "trim, the first value is missing": (NOTHING, "5") + valid,
        };
        foreach hash<auto> i in (columns.pairIterator()) {
            list<auto> column = i.value;
            list<hash<auto>> rows = map ("id": $#, "any": $1), column;
            DataFrame::DataFrame df({"id": (map $1.id, rows), "any": column});
            foreach auto value in (values) {
                foreach string op in ("==", "!=", "<", "<=", ">", ">=") {
                    checkBlocks(df, rows, <DataProviderExpression>{
                        "exp": op,
                        "args": (
                            <DataProviderExpression>{
                                "exp": DP_FUNC_TRIM,
                                "args": (<DataProviderFieldReference>{"field": "any"},),
                            },
                            value,
                        ),
                    }, sprintf("%s: %s %y: ", i.key, op, value));
                }
            }
        }

        # a column of texts with a column of numbers, on both sides
        foreach string type in ("int", "float") {
            foreach auto value in (values) {
                if ((type == "int") != (value.typeCode() == NT_INT)) {
                    continue;
                }
                list<hash<auto>> rows = map ("id": $#, "any": $1, "n": value), texts;
                DataFrame::DataFrame df({"id": (map $1.id, rows), "any": texts, "n": (map value, texts)});
                foreach string op in ("==", "!=", "<", "<=", ">", ">=") {
                    foreach list<string> fields in ((("any", "n"), ("n", "any"))) {
                        checkBlocks(df, rows, <DataProviderExpression>{
                            "exp": op,
                            "args": map <DataProviderFieldReference>{"field": $1}, fields,
                        }, sprintf("%s %s %s with %y: ", fields[0], op, fields[1], value));
                    }
                }
            }
        }
    }

    #! Each text has the same result alone, beside short numbers, and beside other text
    /** A column is compared as a whole only if all its texts are short numbers, so these are the two ways; the number
        is on both sides
    */
    eachTextTest() {
        foreach string text in (getTexts()) {
            foreach list<string> column in (((text,), ("4", text, "7.5"), ("4", text, "abc"))) {
                checkColumn(column, (0, 5, 16, 1000.0), sprintf("%y: ", column));
            }
        }
    }

    #! Columns with only short numbers, and the same columns with one other text or a missing value
    shortNumbersTest() {
        list<string> texts = getTexts();
        list<auto> values = getValues();
        list<string> numbers = select texts, $1.size() <= 15 && $1.isEncodingValid()
            && $1 =~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)\z/;
        checkColumn(numbers, values, "short numbers: ");
        checkColumn(numbers + ("abc",), values, "short numbers and other text: ");
        checkColumn(numbers + (NOTHING,), values, "short numbers and a missing value: ");
        # the texts are checked in parts of 1000
        foreach int size in ((999, 1000, 2000)) {
            list<string> column = map string($1 % 100), xrange(0, size);
            assertEq(size, column.size());
            checkColumn(column, (49,), sprintf("%d texts: ", size));
            foreach string last in (("50", "5\n6", "abc")) {
                checkColumn(column + (last,), (49,), sprintf("%d texts and %y: ", size, last));
            }
        }
    }
%endif
}
