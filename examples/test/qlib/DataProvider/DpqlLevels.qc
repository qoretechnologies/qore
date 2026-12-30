# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the "Software"),
# to deal in the Software without restriction, including without limitation
# the rights to use, copy, modify, merge, publish, distribute, sublicense,
# and/or sell copies of the Software, and to permit persons to whom the
# Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
# FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
# DEALINGS IN THE SOFTWARE.

# The cases of the DpqlLevels-<n>.qtest tests: the limit for the levels of an expression, and chains of the same
# operator, which are one level.  Each test runs one part of the cases (see addPartCase()), and together they run every
# case; a text at the limit takes long to parse in a debug build, so all cases in one test would take several minutes.

#! A limit that a caller chooses
const CallerLimit = 50;

#! The documented limit; a literal, so that a change of the constant is noticed
const Limit = 128;

#! The documented limit with lists that hold only values; a literal as well
const ValueLimit = 224;

#! The documented limit for the places of an expression or a condition; a literal as well
const PlaceLimit = 1000000;

#! The part of each error that names the limit for the places
const PlaceLimitText = "at most 1000000 values, lists, hashes and expressions";

#! The part of each error that names the limit
const LimitText = "at most 128 expressions";

#! The part of each error that names the limit with lists
const ValueLimitText = "at most 224 lists, hashes and expressions";

#! The number of operands in the long chains
const ChainSize = 1000;

#! A thread stack that is too small for the deepest text that is accepted
const SmallStack = 1024 * 1024;

#! A data provider that checks conditions of updates
class DpqlMutationProvider inherits AbstractDataProvider {
    private {
        #! The record type
        hash<string, AbstractDataField> fields;

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "mutation",
            "type": "DpqlMutationProvider",
            "has_record": True,
        };
    }

    constructor(hash<string, AbstractDataField> fields) {
        self.fields = fields;
    }

    string getName() {
        return "mutation";
    }

    #! Checks the condition as it is checked before an update or a delete
    checkCondition(hash<auto> where_cond) {
        checkMutationCondition(where_cond);
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return fields;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

public class DpqlLevelsBase inherits QUnit::Test {
    private {
        #! The part of the cases that this test runs
        int part;

        #! A text for each form of an expression and each place of an operand
        const Forms = (
            "X == abs(1)", "abs(1) != X", "X < 1", "abs(1) >= X", "X === abs(1)", "abs(1) !== X",
            "X in (1, abs(2))", "abs(1) in (X, abs(2))", "abs(1) not in (abs(2), X)",
            "X between abs(1) and abs(2)", "abs(1) between X and abs(2)", "abs(1) between abs(0) and X",
            "X not between abs(1) and abs(2)", "X like concat('a', 'b')", "concat('a', 'b') like X",
            "X =~ /a/", "X =~ /a/i", "X !~ /a/",
            "!(X == abs(1))", "X && abs(1)", "abs(1) && X && abs(2)", "abs(1) || X", "X || abs(1)",
            "X + abs(1)", "abs(1) + X + abs(2)", "abs(1) - X", "X - abs(1)", "abs(1) - X + abs(2)",
            "abs(1) * X * abs(2)", "X / abs(1)", "abs(1) % X", "abs(1) * X / abs(2)", "abs(1) + abs(2) * X",
            "concat(X, abs(1))", "concat(abs(1), X, abs(2))",
            # the other operand has an operator of its own
            "X || @t && @u", "X || !@t", "X && !@t", "X + @a * @b", "X == @a + @b", "X == @a * @b",
            "concat(X, @t || @u)", "concat(X, @t && @u)", "concat(X, !@t)", "concat(X, @a + @b)",
            "map X, @t || @u", "map X, @t && @u", "map X, !@t", "X && @t == 1",
            # the other operand is read directly after the deep one
            "X * @t", "X * @l[0]", "X * exists @a", "X * first @l",
            # a group is the operand of a prefix operator, or the start of it
            "first (X)", "first (X) + abs(1)", "first (abs(1)) + X", "first (X) * abs(1)", "first (X) == abs(1)",
            "first (X) && @t", "first (X) || @t && @u", "map (X), (abs(1))", "map (abs(1)), (X)",
            "map (X) + 1, (abs(1)) * 2", "map (abs(1)) + 1, (X) * 2", "abs(1) + first (X)",
            "map X, (first @l)", "map abs(1), X", "map abs(@a) + X, @l", "@l[*].x + X", "X + @l[*].x",
        );

        #! Each accessor, after each kind of start
        const Accessors = (
            {"start": "@l", "accessor": "[0]"},
            {"start": "@l", "accessor": "[1..2]"},
            {"start": "@l", "accessor": "{a, b}"},
            {"start": "@l[0]", "accessor": ".n"},
            {"start": "exists @l", "accessor": "[0]"},
            {"start": "@l", "accessor": "[*]"},
            {"start": "@l", "accessor": "{*}"},
            {"start": "@l[*]", "accessor": "[0]"},
            {"start": "@l[*]", "accessor": "{a, b}"},
            {"start": "@l[*].x", "accessor": "[0]"},
            {"start": "@l[*]{a, b}", "accessor": "[0]"},
            {"start": "@l[*]{*}", "accessor": "[0]"},
            {"start": "@l[*].x.@\"a b\"", "accessor": "[0]"},
            {"start": "@l[0][1][2][*]", "accessor": "[0]"},
            {"start": "abs(@a) + @l", "accessor": "[0]"},
        );

        #! Each short form with levels of its own; they count inside other expressions
        const ShortForms = (
            "@l[0]", "@l{a, b}", "@l[*]", "@l{*}", "@l[*][*]", "@l[*]{*}", "@l{*}{*}", "@l[*][0]", "@l[*]{a, b}",
            "@l[*].x", "@l[*].@\"a b\"", "@l{*}.x", "@l[0][1][2][*]", "@l[0][1][2]{*}", "exists @a", "first @l",
            "map @a, @l", "@a + 1", "@a * 2",
        );
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "levels of a text", \textTest());
        addPartCase(1, "the error for a text", \textErrorTest());
        addPartCase(2, "levels beside each other", \siblingTest());
        addPartCase(1, "a parser reads another text after a refusal", \reuseTest());
        addPartCase(1, "brackets of literals", \literalTest());
        addPartCase(1, "long chains", \chainTest());
        addPartCase(1, "the form of a chain", \chainFormTest());
        addPartCase(1, "values of chains", \chainValueTest());
        addPartCase(1, "levels of an expression given as a hash", \hashTest());
        addPartCase(1, "levels of an expression that is prepared", \prepareTest());
        addPartCase(1, "an expression that is an argument in many places", \sharedTest());
        addPartCase(1, "expressions in list arguments", \listTest());
        addPartCase(1, "lists of values", \valueTest());
        addPartCase(1, "lists of values in every method that reads an expression", \valueMethodTest());
        addPartCase(1, "lists of values in a condition of an update", \valueMutationTest());
        addPartCase(1, "levels of hashes that are no expressions", \valueHashTest());
        addPartCase(1, "levels of hashes in the JSON / YAML format", \transportHashTest());
        addPartCase(5, "the number of places", \placeTest());
        addPartCase(5, "values that stand in several places", \sharedPlaceTest());
        addPartCase(5, "the places of a condition with the values of its templates", \conditionPlaceTest());
        addPartCase(5, "the levels of a condition", \conditionLevelTest());
        addPartCase(6, "other keys of an expression", \otherKeyTest());
        addPartCase(6, "a hash condition of a search", \searchPlaceTest());
        addPartCase(6, "a lower limit for a condition from outside", \callerPlaceTest());
        addPartCase(3, "each form counts the levels of its expression, first half", \formTest(), 0);
        addPartCase(4, "each form counts the levels of its expression, second half", \formTest(), 1);
        addPartCase(2, "each accessor counts the levels of its expression", \accessorTest());
        addPartCase(2, "the levels of short forms count inside other expressions", \shortFormTest());
        addPartCase(2, "the deepest expressions survive the way to text and back", \roundTripTest());
        addPartCase(2, "a thread with a small stack", \smallStackTest());

        set_return_value(main());
    }

    #! Adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns the texts with the given number of levels
    private static hash<string, string> getTexts(int n) {
        return {
            "parentheses": strmul("(", n) + "@a == 1" + strmul(")", n),
            "negations": strmul("!", n) + "@t",
            "calls": strmul("abs(", n) + "@a" + strmul(")", n),
            "calls and parentheses": strmul("abs((", n / 2) + (n % 2 ? "abs(@a)" : "@a") + strmul("))", n / 2),
            "negations and parentheses": strmul("!(", n) + "@t" + strmul(")", n),
            "negated conditions": strmul("!(@t && ", n / 2) + (n % 2 ? "!@t" : "@t") + strmul(")", n / 2),
            "last operand": strmul("1 - (", n - 1) + "1 - @a" + strmul(")", n - 1),
            "subtractions": "@a" + strmul(" - 1", n),
            "divisions": "@a" + strmul(" / 1", n),
            "changes between operators": "@a" + strmul(" + 1 - 1", n / 2) + (n % 2 ? " + 1" : ""),
            "indexes": "@l" + strmul("[0]", n),
            "operand of a prefix operator": strmul("first ", n) + "@l",
            "operand of a prefix operator in parentheses": strmul("first (", n) + "@l" + strmul(")", n),
        };
    }

    #! Returns a chain with two arguments on each level, with the given number of levels
    private static hash<DataProviderExpression> getNested(int n) {
        hash<DataProviderExpression> exp = <DataProviderExpression>{
            "exp": "-", "args": (<DataProviderFieldReference>{"field": "a"}, 1),
        };
        for (int i = 1; i < n; ++i) {
            exp = <DataProviderExpression>{"exp": "-", "args": (exp, 1)};
        }
        return exp;
    }

    #! prepareExpression() counts the levels before it calls itself for each of them
    prepareTest() {
        hash<DataProviderExpression> exp = DpqlLevelsBase::getNested(Limit);
        hash<DataProviderExpression> prepared = AbstractDataProvider::prepareExpression(exp);
        assertEq(1000 - Limit, AbstractDataProvider::evalGenericExpression({"a": 1000}, prepared));
        assertEq(prepared, AbstractDataProvider::prepareExpressionArg(exp));

        exp = DpqlLevelsBase::getNested(Limit + 1);
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", LimitText, \AbstractDataProvider::prepareExpression(), (exp,));
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", LimitText, \AbstractDataProvider::prepareExpressionArg(),
            (exp,));
    }

    #! The same expression can be both arguments on each level, as with aliases in YAML
    /** The number of places doubles with each level; the check must not make a list of them. With too many levels, it
        ends at the first place that is too deep.
    */
    sharedTest() {
        hash<auto> exp = {"exp": "==", "args": ({"field": "a"}, 1)};
        for (int i = 1; i <= Limit; ++i) {
            if (i == 8) {
                assertFalse(DpqlParser::hasTooManyLevels(exp));
            }
            list<auto> args = (exp, exp);
            exp = {"exp": "&&", "args": args};
        }
        assertTrue(DpqlParser::hasTooManyLevels(exp));
        # the limit is also found if only the last or only the first argument is too deep
        hash<auto> deep = {"exp": "!", "args": ({"field": "a"},)};
        for (int i = 1; i < Limit; ++i) {
            deep = {"exp": "!", "args": (deep,)};
        }
        assertFalse(DpqlParser::hasTooManyLevels(deep));
        hash<auto> flat = {"exp": "!", "args": ({"field": "a"},)};
        foreach list<auto> args in (((deep, flat), (flat, deep), (flat, deep, flat))) {
            assertTrue(DpqlParser::hasTooManyLevels({"exp": "&&", "args": args}));
        }
    }

    #! Expressions in a list argument count; the list has no level of its own
    listTest() {
        # each: the arguments that give a value a place in a list
        hash<string, code<list<auto>(auto)>> places = {
            "list": list<auto> sub (auto v) { return ({"field": "a"}, (v,)); },
            "end of a list": list<auto> sub (auto v) { return ({"field": "a"}, (1, "x", NOTHING, v)); },
            "lists beside each other": list<auto> sub (auto v) { return ((1, 2), (v,), (3,)); },
        };
        foreach hash<auto> i in (places.pairIterator()) {
            code<list<auto>(auto)> c = i.value;
            hash<auto> exp = {"exp": DP_SEARCH_OP_IN, "args": c(1)};
            for (int n = 1; n < Limit; ++n) {
                exp = {"exp": DP_SEARCH_OP_IN, "args": c(exp)};
            }
            assertFalse(DpqlParser::hasTooManyLevels(exp), i.key + ": as many as allowed");
            assertTrue(DpqlParser::hasTooManyLevels({"exp": DP_SEARCH_OP_IN, "args": c(exp)}), i.key + ": one more");
        }

        # typed expressions, with each way that calls itself for the lists or the expressions in them
        hash<DataProviderExpression> exp = DpqlLevelsBase::getExpression(1);
        for (int n = 1; n <= Limit; ++n) {
            exp = <DataProviderExpression>{"exp": DP_SEARCH_OP_IN, "args": (<DataProviderFieldReference>{"field": "a"},
                (exp,))};
        }
        assertThrows("DPQL-SERIALIZE-ERROR", LimitText, \DataProvider::serializeDpqlExpression(), (exp,));
        assertThrows("EXPRESSION-SERIALIZE-ERROR", LimitText, \DataProvider::serializeExpressionToJson(), (exp,));
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", LimitText, \AbstractDataProvider::prepareExpression(), (exp,));

        # a list that is given as an argument itself
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", LimitText, \AbstractDataProvider::prepareExpressionArg(),
            ((1, exp),));
        assertEq((1, 2), AbstractDataProvider::prepareExpressionArg((1, 2)));

        # an expression in a list in a list is one level below that list
        hash<auto> inner = {"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, 1)};
        for (int n = 1; n < Limit - 2; ++n) {
            inner = {"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, inner)};
        }
        assertFalse(DpqlParser::hasTooManyLevels({"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, ((inner,),))}));
        inner = {"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, inner)};
        assertFalse(DpqlParser::hasTooManyLevels({"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, (inner,))}));
        assertTrue(DpqlParser::hasTooManyLevels({"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, ((inner,),))}));
        assertFalse(DpqlParser::hasTooManyLevels({"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"},
            (map $1, xrange(0, ChainSize)))}));
    }

    #! Returns a value in the given number of lists
    private static auto getLists(int levels, auto v = 1) {
        for (int n = 0; n < levels; ++n) {
            list<auto!> outer = ();
            push outer, v;
            v = outer;
        }
        return v;
    }

    #! Returns the given number of expressions inside each other; the innermost one compares a field with the value
    private static hash<DataProviderExpression> getComparison(int levels, auto v) {
        hash<DataProviderExpression> exp = <DataProviderExpression>{"exp": DP_SEARCH_OP_EQ,
            "args": (<DataProviderFieldReference>{"field": "a"}, v)};
        for (int n = 1; n < levels; ++n) {
            exp = <DataProviderExpression>{"exp": DP_SEARCH_OP_NOT, "args": (exp,)};
        }
        return exp;
    }

    #! A list argument has no level of its own, but each list in a list has one: the expression has the first level
    valueTest() {
        assertEq(ValueLimit, DpqlMaxValueLevels);
        foreach int around in ((1, 2, 64, Limit - 1, Limit)) {
            int most = ValueLimit - around + 1;
            hash<DataProviderExpression> exp = DpqlLevelsBase::getComparison(around, DpqlLevelsBase::getLists(most));
            assertNothing(DpqlParser::getLevelProblem(exp), sprintf("%d expressions: as many as allowed", around));
            assertFalse(DpqlParser::hasTooManyLevels(exp), sprintf("%d expressions", around));
            exp = DpqlLevelsBase::getComparison(around, DpqlLevelsBase::getLists(most + 1));
            assertRegex(ValueLimitText, DpqlParser::getLevelProblem(exp) ?? "",
                sprintf("%d expressions: one more", around));
            assertTrue(DpqlParser::hasTooManyLevels(exp), sprintf("%d expressions: one more", around));
        }
        # lists don't make room for more expressions
        assertRegex(LimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(Limit + 1, (1,))) ?? "");

        # an expression in the lists has the limit of expressions, at each place
        hash<DataProviderExpression> inner = DpqlLevelsBase::getComparison(1, 1);
        assertNothing(DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1,
            DpqlLevelsBase::getLists(Limit - 1, inner))));
        foreach int lists in ((Limit, Limit + 1, ValueLimit - 1, ValueLimit)) {
            foreach auto place in (((inner,), (1, inner), (inner, 1), ("x", inner, NOTHING))) {
                auto v = DpqlLevelsBase::getLists(lists - 1, place);
                assertRegex(LimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1, v)) ?? "",
                    sprintf("an expression in %d lists", lists));
            }
        }
        # the deepest list counts, wherever it is
        foreach int pos in (xrange(0, 3)) {
            list<auto!> l = (1, (1, 2), 3);
            l[pos] = DpqlLevelsBase::getLists(ValueLimit - 1);
            assertNothing(DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1, l)), "position " + pos);
            l[pos] = DpqlLevelsBase::getLists(ValueLimit);
            assertRegex(ValueLimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1, l)) ?? "",
                "position " + pos);
        }
    }

    #! Each method reads as many lists as allowed, and refuses one more with its own error
    valueMethodTest() {
        hash<string, AbstractDataField> fields = {
            "a": new QoreDataField("a", "a field", AbstractDataProviderTypeMap."any"),
        };
        hash<string, hash<auto>> methods = {
            "text": {"err": "DPQL-SERIALIZE-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                string text = DataProvider::serializeDpqlExpression(exp);
                assertEq(ValueLimit, text.split("(").size() - 1);
            }},
            "transport": {"err": "EXPRESSION-SERIALIZE-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                hash<auto> h = DataProvider::serializeExpressionToJson(exp);
                assertEq(exp, DataProvider::deserializeExpressionFromJson(h));
            }},
            "deserialization": {"err": "EXPRESSION-DESERIALIZE-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                assertEq(exp, DataProvider::deserializeExpressionFromJson(exp));
            }},
            "preparation": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                hash<DataProviderExpression> prepared = AbstractDataProvider::prepareExpression(exp);
                assertEq(exp.args[1], prepared.args[1]);
                assertTrue(AbstractDataProvider::evalGenericExpression({"a": exp.args[1]}, prepared));
                assertFalse(AbstractDataProvider::evalGenericExpression({"a": 1}, prepared));
            }},
            "type": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                assertEq("bool", ExpressionTypes::getType(exp, fields).getName());
            }},
            "split": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (hash<DataProviderExpression> exp) {
                assertEq(exp, AbstractDataProvider::splitPushdownableExpression(exp, {}).client);
            }},
            "description": {"err": "INVALID-EXPRESSION", "call": sub (hash<DataProviderExpression> exp) {
                assertRegex("a", DataProvider::renderExpression(exp));
            }},
        };
        foreach hash<auto> i in (methods.pairIterator()) {
            code c = i.value.call;
            c(DpqlLevelsBase::getComparison(1, DpqlLevelsBase::getLists(ValueLimit)));
            *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () {
                c(DpqlLevelsBase::getComparison(1, DpqlLevelsBase::getLists(ValueLimit + 1)));
            });
            assertEq(i.value.err, ex.err, i.key + ": one more");
            assertRegex(ValueLimitText, ex.desc ?? "", i.key + ": the error names the limit");
        }

        DpqlParser parser();
        assertEq((), parser.validate(DpqlLevelsBase::getComparison(1, DpqlLevelsBase::getLists(ValueLimit)), fields));
        list<hash<DpqlDiagnostic>> diags = parser.validate(DpqlLevelsBase::getComparison(1,
            DpqlLevelsBase::getLists(ValueLimit + 1)), fields);
        assertEq(("DPQL-E015",), map $1.code, diags);
        assertRegex(ValueLimitText, diags[0].message);
        diags = parser.validateSearchExpression(DpqlLevelsBase::getComparison(1,
            DpqlLevelsBase::getLists(ValueLimit + 1)), {});
        assertEq(("DPQL-E015",), map $1.code, diags);
        assertRegex(ValueLimitText, diags[0].message);
    }

    #! Returns a value in the given number of hashes
    private static auto getHashes(int levels, auto v = 1) {
        for (int n = 0; n < levels; ++n) {
            hash<auto!> outer = {};
            outer.k = v;
            v = outer;
        }
        return v;
    }

    #! A hash that is no expression has a level, and so has each list in it
    valueHashTest() {
        # in an argument, the hashes are below the expression
        assertNothing(DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1,
            DpqlLevelsBase::getHashes(ValueLimit - 1))));
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1,
            DpqlLevelsBase::getHashes(ValueLimit))) ?? "");
        # alone, the outermost one has the first level
        assertNothing(DpqlParser::getLevelProblem(DpqlLevelsBase::getHashes(ValueLimit)));
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getHashes(ValueLimit + 1)) ?? "");
        # a list in a hash
        assertNothing(DpqlParser::getLevelProblem({"k": DpqlLevelsBase::getLists(ValueLimit - 1)}));
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem({"k": DpqlLevelsBase::getLists(ValueLimit)}) ?? "");
        # hashes and lists in turn
        auto v = 1;
        for (int n = 0; n < ValueLimit / 2; ++n) {
            v = {"k": (v,)};
        }
        assertNothing(DpqlParser::getLevelProblem(v));
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem({"k": v}) ?? "");
        # each key is read, whatever its place is
        foreach string key in (("a", "b", "c")) {
            hash<auto!> h = {"a": 1, "b": 2, "c": 3};
            h{key} = DpqlLevelsBase::getLists(ValueLimit);
            assertRegex(ValueLimitText, DpqlParser::getLevelProblem(h) ?? "", key);
            assertRegex(ValueLimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getComparison(1, h)) ?? "", key);
        }
        # an expression in a hash has the limit of expressions
        hash<DataProviderExpression> inner = DpqlLevelsBase::getComparison(1, 1);
        assertNothing(DpqlParser::getLevelProblem(DpqlLevelsBase::getHashes(Limit - 1, inner)));
        assertRegex(LimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getHashes(Limit, inner)) ?? "");
        # other keys of an expression in the JSON / YAML format, and a name that is no text
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem({"exp": DP_SEARCH_OP_EQ, "args": (1, 1),
            "other": DpqlLevelsBase::getLists(ValueLimit)}) ?? "");
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem({"exp": DpqlLevelsBase::getLists(ValueLimit)}) ?? "");
        assertNothing(DpqlParser::getLevelProblem({"exp": DP_SEARCH_OP_EQ, "args": (1, 1), "other": (1, 2)}));
        assertNothing(DpqlParser::getLevelProblem({"exp": DP_FUNC_NOW}));
        assertNothing(DpqlParser::getLevelProblem({}));
    }

    #! The hash that marks a value in the JSON / YAML format has no level, so that each accepted value can come back
    transportHashTest() {
        foreach auto v in ((DpqlLevelsBase::getLists(ValueLimit), DpqlLevelsBase::getHashes(ValueLimit - 1),
            DpqlLevelsBase::getLists(ValueLimit - 1, {"a": 1}))) {
            hash<DataProviderExpression> exp = DpqlLevelsBase::getComparison(1, v);
            assertEq(exp, DataProvider::deserializeExpressionFromJson(DataProvider::serializeExpressionToJson(exp)));
        }
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", ValueLimitText, \DataProvider::deserializeExpressionFromJson(),
            {"k": DpqlLevelsBase::getLists(ValueLimit + 1)});
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", ValueLimitText, \DataProvider::deserializeExpressionFromJson(),
            {"value": DpqlLevelsBase::getLists(ValueLimit + 1)});
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", ValueLimitText, \DataProvider::deserializeExpressionArgFromJson(),
            {"value": DpqlLevelsBase::getLists(ValueLimit + 1)});
        auto lists = DpqlLevelsBase::getLists(ValueLimit);
        assertEq(lists, DataProvider::deserializeExpressionArgFromJson({"value": lists}));
        # only the outermost one marks a value; those in it are data
        auto v = 1;
        for (int n = 0; n < ValueLimit; ++n) {
            v = {"value": v};
        }
        assertNothing(DpqlParser::getLevelProblem({"exp": DP_SEARCH_OP_EQ, "args": (1, v)}));
        assertRegex(ValueLimitText,
            DpqlParser::getLevelProblem({"exp": DP_SEARCH_OP_EQ, "args": (1, {"value": v})}) ?? "");
        foreach auto simple in ((1, "x", NOTHING, NULL, ())) {
            assertNothing(DpqlParser::getLevelProblem({"value": simple}));
            assertNothing(DpqlParser::getLevelProblem({"exp": DP_SEARCH_OP_EQ, "args": (1, {"value": simple})}));
        }
    }

    #! Returns the number of places of an expression or a value
    private static int getPlaces(auto v) {
        int places = 0;
        *string problem = DpqlParser::addPlaces(v, \places);
        return exists problem ? -1 : places;
    }

    #! Each value has a place, and so has each list, hash and expression
    placeTest() {
        assertEq(PlaceLimit, DpqlMaxPlaces);
        hash<auto> rows = {
            "a value": {"v": 1, "n": 1},
            "a list": {"v": (1, 2), "n": 3},
            "an empty list": {"v": (), "n": 1},
            "a list in a list": {"v": (1, (2, 3)), "n": 5},
            "a hash": {"v": {"a": 1, "b": (1, 2)}, "n": 5},
            "an expression": {"v": DpqlLevelsBase::getComparison(1, 1), "n": 3},
            "an expression in an expression": {"v": DpqlLevelsBase::getComparison(2, 1), "n": 4},
            "a list argument": {"v": DpqlLevelsBase::getComparison(1, (1, 2)), "n": 5},
            "a value in the JSON format": {"v": {"exp": DP_SEARCH_OP_EQ, "args": ({"value": 1}, {"value": (1, 2)})},
                "n": 5},
            "an expression without arguments": {"v": {"exp": DP_FUNC_NOW}, "n": 1},
            "an argument that is not in a list": {"v": {"exp": DP_FUNC_ABS, "args": 1}, "n": 2},
        };
        foreach hash<auto> i in (rows.pairIterator()) {
            assertEq(i.value.n, DpqlLevelsBase::getPlaces(i.value.v), i.key);
        }
        # the places are added to those before
        int places = 10;
        assertNothing(DpqlParser::addPlaces((1, 2), \places));
        assertEq(13, places);
        places = PlaceLimit - 3;
        assertNothing(DpqlParser::addPlaces((1, 2), \places));
        assertEq(PlaceLimit, places);
        places = PlaceLimit - 2;
        assertRegex(PlaceLimitText, DpqlParser::addPlaces((1, 2), \places) ?? "");
        places = PlaceLimit;
        assertRegex(PlaceLimitText, DpqlParser::addPlaces(1, \places) ?? "");

        # the expression, the field, the list and its values
        list<auto> values = map $1, xrange(1, PlaceLimit - 2);
        hash<DataProviderExpression> exp = DpqlLevelsBase::getComparison(1, values);
        assertEq(PlaceLimit, DpqlLevelsBase::getPlaces(exp));
        assertEq(2, DataProvider::serializeExpressionToJson(exp).args.size());
        push values, 1;
        exp = DpqlLevelsBase::getComparison(1, values);
        assertThrows("EXPRESSION-SERIALIZE-ERROR", PlaceLimitText, \DataProvider::serializeExpressionToJson(), (exp,));
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", PlaceLimitText, \AbstractDataProvider::prepareExpression(),
            (exp,));
        hash<string, AbstractDataField> fields = {
            "a": new QoreDataField("a", "a number", AbstractDataProviderTypeMap."int"),
        };
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", PlaceLimitText,
            \AbstractDataProvider::checkMutationExpressionValues(), (fields, exp));
        # a plain hash condition of an update: the hash, the operator with its name, the list and its values
        DpqlMutationProvider provider(fields);
        values = map $1, xrange(1, PlaceLimit - 3);
        provider.checkCondition({"a": {"op": DP_SEARCH_OP_IN, "arg": values}});
        push values, 1;
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", PlaceLimitText, \provider.checkCondition(),
            {"a": {"op": DP_SEARCH_OP_IN, "arg": values}});
        # the levels of such a condition are checked as well
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", ValueLimitText, \provider.checkCondition(),
            {"a": {"op": DP_SEARCH_OP_IN, "arg": DpqlLevelsBase::getLists(ValueLimit)}});
        assertThrows("WHERE-ERROR", PlaceLimitText, \DataProviderCondition::prepare(), (exp,));
        list<hash<DpqlDiagnostic>> diags = (new DpqlParser()).validate(exp, fields);
        assertEq(("DPQL-E015",), map $1.code, diags);
        assertRegex(PlaceLimitText, diags[0].message);
    }

    #! Keys that an expression does not use are counted, as an error can show them
    otherKeyTest() {
        list<auto> ten = map $1, xrange(1, 11);
        hash<string, hash<auto>> rows = {
            "no expression": {"v": {"a": "s", "x": ten}, "n": 13},
            "one more key": {"v": {"exp": "s", "x": ten}, "n": 13},
            "two more keys": {"v": {"exp": "s", "x": ten, "y": 1}, "n": 14},
            "a key more than the arguments": {"v": {"exp": "s", "args": (1,), "x": ten}, "n": 14},
            "one more key, one level down": {"v": {"a": {"exp": "s", "x": ten}}, "n": 14},
        };
        foreach hash<auto> i in (rows.pairIterator()) {
            assertEq(i.value.n, DpqlLevelsBase::getPlaces(i.value.v), i.key);
        }
        # the levels in such a key count as well
        auto lists = DpqlLevelsBase::getLists(230);
        foreach hash<auto> v in (({"exp": "s", "x": lists}, {"a": {"exp": "s", "x": lists}},
            {"exp": "s", "args": (1,), "x": lists})) {
            assertRegex(ValueLimitText, DpqlParser::getLevelProblem(v) ?? "");
        }
    }

    #! A hash condition of a search is checked once, before the first record is read
    searchPlaceTest() {
        DpqlMutationProvider provider({
            "a": new QoreDataField("a", "any value", AbstractDataProviderTypeMap."any"),
        });
        # the hash, the operator with its name, the list and its values
        list<auto> values = map $1, xrange(1, PlaceLimit - 3);
        hash<auto> cond = {"a": {"op": DP_SEARCH_OP_IN, "arg": values}};
        assertEq(PlaceLimit, DpqlLevelsBase::getPlaces(cond));
        assertEq(cond, provider.getSearchExpression(cond));
        push values, 1;
        cond = {"a": {"op": DP_SEARCH_OP_IN, "arg": values}};
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", PlaceLimitText, \provider.getSearchExpression(), cond);
        cond = {"a": DpqlLevelsBase::getLists(ValueLimit)};
        assertThrows("DATA-PROVIDER-EXPRESSION-ERROR", ValueLimitText, \provider.getSearchExpression(), cond);
        assertNothing(provider.getSearchExpression());
        assertEq({}, provider.getSearchExpression({}));
    }

    #! Code that takes a condition from outside can accept fewer places
    callerPlaceTest() {
        string text = "at most 50 values.*there are at least ";
        code<hash<auto>(int)> get_list = hash<auto> sub (int n) {
            # the expression, the field, the list and its values
            return {"exp": DP_SEARCH_OP_IN, "args": ({"field": "a"}, {"value": (map $1, xrange(0, n - 4))})};
        };
        # {"field": ...} is a hash with a value in the JSON / YAML format
        assertEq(CallerLimit, DpqlLevelsBase::getPlaces(get_list(CallerLimit)));
        assertEq(DP_SEARCH_OP_IN, DataProvider::deserializeExpressionFromJson(get_list(CallerLimit), CallerLimit).exp);
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", text + "51;", \DataProvider::deserializeExpressionFromJson(),
            (get_list(CallerLimit + 1), CallerLimit));
        assertEq(CallerLimit + 1 - 4, DataProvider::deserializeExpressionFromJson(get_list(CallerLimit + 1)).args[1].size());

        # nested lists that are within the limit alone, but not together
        list<auto> l = map $1, xrange(0, 20);
        hash<auto> cond = {"a": (l, l), "b": {"c": (l,)}};
        assertThrows("MY-ERROR", text, \DpqlParser::checkLevels(), ("MY-ERROR", cond, CallerLimit));
        DpqlParser::checkLevels("MY-ERROR", cond);
        int n = DpqlLevelsBase::getPlaces(cond);
        assertEq(67, n);
        DpqlParser::checkLevels("MY-ERROR", cond, n);
        assertThrows("MY-ERROR", "at most 66 values.*at least 67;", \DpqlParser::checkLevels(),
            ("MY-ERROR", cond, n - 1));

        # a condition in parts has one count
        int places = 0;
        assertNothing(DpqlParser::addPlaces(l, \places, CallerLimit));
        assertNothing(DpqlParser::addPlaces(l, \places, CallerLimit));
        assertRegex(text, DpqlParser::addPlaces(l, \places, CallerLimit) ?? "");
        # one value, an argument and no place at all
        assertEq(1, DataProvider::deserializeExpressionArgFromJson({"value": 1}, 1));
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", "at most 2 values.*at least 4;",
            \DataProvider::deserializeExpressionArgFromJson(), ({"value": (1, 2, 3)}, 2));
        assertRegex("at most 0 values", DpqlParser::getLevelProblem(1, 0) ?? "");

        # the general limit can't be raised, and the levels are checked as well
        list<auto> values = map $1, xrange(1, PlaceLimit + 1);
        foreach *int max in ((NOTHING, PlaceLimit, PlaceLimit + 10)) {
            assertRegex(PlaceLimitText, DpqlParser::getLevelProblem(values, max) ?? "");
        }
        assertRegex(ValueLimitText, DpqlParser::getLevelProblem(DpqlLevelsBase::getLists(ValueLimit + 2), 1000)
            ?? "");
        # the text has nothing of the condition
        assertEq(-1, (DpqlParser::getLevelProblem({"secret_name": l}, 1) ?? "secret_name").find("secret_name"));
    }

    #! What stands in several places counts once for each of them, with everything in it
    sharedPlaceTest() {
        list<auto> values = map $1, xrange(1, 1000);
        assertEq(1000, DpqlLevelsBase::getPlaces(values));
        # the expression and 999 times the list
        list<auto> args = map values, xrange(1, 1000);
        assertEq(999001, DpqlLevelsBase::getPlaces({"exp": DP_OP_OR, "args": args}));
        push args, values;
        assertEq(-1, DpqlLevelsBase::getPlaces({"exp": DP_OP_OR, "args": args}));
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", PlaceLimitText, \DataProvider::deserializeExpressionFromJson(),
            {"exp": DP_OP_OR, "args": args});
        # the same as values of hashes, and as the values of a hash that is no expression
        assertEq(-1, DpqlLevelsBase::getPlaces({"exp": DP_OP_OR, "args": (map hash<auto>{"value": $1}, args)}));
        hash<auto> h = map {$1.toString(): values}, xrange(1, 1001);
        assertEq(-1, DpqlLevelsBase::getPlaces(h));
        remove h."1000";
        assertEq(999001, DpqlLevelsBase::getPlaces(h));
        # twice on each level: the places double, so that the whole of a small value counts
        foreach code<hash<auto>(auto)> c in ((
            hash<auto> sub (auto v) { return {"exp": DP_OP_AND, "args": (v, v)}; },
            hash<auto> sub (auto v) { return {"a": v, "b": v}; },
        )) {
            auto v = 1;
            for (int n = 0; n < 8; ++n) {
                v = c(v);
            }
            assertEq(511, DpqlLevelsBase::getPlaces(v));
            int places = PlaceLimit - 511;
            assertNothing(DpqlParser::addPlaces(v, \places));
            assertEq(PlaceLimit, places);
            places = PlaceLimit - 510;
            assertRegex(PlaceLimitText, DpqlParser::addPlaces(v, \places) ?? "");
        }
        # 2^65 places are refused although there are only 64 levels
        auto v = 1;
        for (int n = 0; n < 64; ++n) {
            v = {"a": v, "b": v};
        }
        assertEq(-1, DpqlLevelsBase::getPlaces(v));
    }

    #! Returns a reference to a template that has the given value
    private static hash<DataProviderTemplateReference> getTemplate(string name) {
        return <DataProviderTemplateReference>{"tmpl_context": "dpqllevels", "tmpl_value": name,
            "raw": "$dpqllevels:" + name};
    }

    #! There is one count for a condition, with the values of its template references
    conditionPlaceTest() {
        hash<string, auto> values = {
            "small": 1,
            "list": (map $1, xrange(1, 500000)),
            "lists": DpqlLevelsBase::getLists(ValueLimit),
        };
        AbstractDataProvider::clearTemplateCallbacks();
        AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> tc) {
            return values{val};
        });
        on_exit AbstractDataProvider::clearTemplateCallbacks();

        hash<DataProviderTemplateReference> list_ref = DpqlLevelsBase::getTemplate("list");
        # the value of the template is within the limit alone, and so is the condition without it
        assertEq(500000, DpqlLevelsBase::getPlaces(values.list));
        # the reference is resolved first, so that the refusal comes before the other values are read
        foreach hash<auto> cond in ((
            {"a": list_ref, "b": values.list},
            {"a": {"x": list_ref, "y": values.list}},
            {"a": dp_op_not(dp_op_in((list_ref, values.list)))},
            <DataProviderExpression>{"exp": DP_SEARCH_OP_IN, "args": (<DataProviderFieldReference>{"field": "a"},
                list_ref, values.list)},
        )) {
            assertGt(0, DpqlLevelsBase::getPlaces(cond));
            assertThrows("WHERE-ERROR", PlaceLimitText, \DataProviderCondition::prepare(), (cond,));
        }
        # the values of two templates are added; the next condition starts again
        assertThrows("WHERE-ERROR", PlaceLimitText, \DataProviderCondition::prepare(),
            ({"a": list_ref, "b": list_ref},));
        assertTrue(DataProviderCondition::prepare({"a": DpqlLevelsBase::getTemplate("small")}).fits({"a": 1}));
    }

    #! The levels of a condition and of the values of its template references count together
    conditionLevelTest() {
        hash<string, auto> values = {
            "lists": DpqlLevelsBase::getLists(ValueLimit - 1),
            "too many": DpqlLevelsBase::getLists(ValueLimit + 2),
        };
        AbstractDataProvider::clearTemplateCallbacks();
        AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> tc) {
            return values{val};
        });
        on_exit AbstractDataProvider::clearTemplateCallbacks();

        auto most = DpqlLevelsBase::getLists(ValueLimit - 1);
        assertTrue(DataProviderCondition::prepare({"a": most}).fits({"a": most}));
        assertThrows("WHERE-ERROR", ValueLimitText, \DataProviderCondition::prepare(),
            ({"a": DpqlLevelsBase::getLists(ValueLimit)},));
        assertThrows("WHERE-ERROR", LimitText, \DataProviderCondition::prepare(),
            (DpqlLevelsBase::getComparison(Limit + 1, 1),));

        hash<DataProviderTemplateReference> ref = DpqlLevelsBase::getTemplate("lists");
        assertTrue(DataProviderCondition::prepare({"a": ref}).fits({"a": most}));
        assertThrows("WHERE-ERROR", ValueLimitText, \DataProviderCondition::prepare(),
            ({"a": DpqlLevelsBase::getTemplate("too many")},));
        foreach hash<auto> cond in ((
            {"a": DpqlLevelsBase::getHashes(8, ref)},
            {"a": dp_op_in(DpqlLevelsBase::getLists(8, ref))},
            DpqlLevelsBase::getComparison(8, ref),
        )) {
            assertThrows("WHERE-ERROR", ValueLimitText, \DataProviderCondition::prepare(), (cond,));
        }
    }

    #! The checks of the values in a condition of an update call themselves for each list
    valueMutationTest() {
        QoreDataField field("a", "a number", AbstractDataProviderTypeMap."int");
        AbstractDataProvider::checkMutationConditionValue("a", field, DpqlLevelsBase::getLists(ValueLimit));
        AbstractDataProvider::checkMutationConditionValue("a", field, {"op": DP_SEARCH_OP_IN,
            "arg": DpqlLevelsBase::getLists(ValueLimit)});
        assertThrows("FIELD-VALUE-ERROR", "missing value",
            \AbstractDataProvider::checkMutationConditionValue(), ("a", field, {"op": DP_SEARCH_OP_IN,
                "arg": DpqlLevelsBase::getLists(ValueLimit, "")}));
    }

    #! Returns the error of a call
    private static *hash<ExceptionInfo> getError(code<nothing()> c) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    textTest() {
        assertEq(Limit, DpqlMaxExpressionLevels);
        hash<string, string> good = DpqlLevelsBase::getTexts(Limit);
        hash<string, string> bad = DpqlLevelsBase::getTexts(Limit + 1);
        foreach string key in (keys good) {
            *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () {
                DataProvider::parseDpqlExpression(good{key});
            });
            assertNothing(ex.desc, key + ": as many as allowed");
            ex = DpqlLevelsBase::getError(sub () { DataProvider::parseDpqlExpression(bad{key}); });
            assertEq("DPQL-PARSE-ERROR", ex.err, key + ": one more");
            assertRegex(LimitText, ex.desc ?? "", key + ": the error names the limit");
        }
    }

    textErrorTest() {
        # the limit is met before the end of the text is
        foreach string start in (("!", "(", "abs(", "first ", "first (")) {
            assertThrows("DPQL-PARSE-ERROR", LimitText, \DataProvider::parseDpqlExpression(),
                strmul(start, Limit + 1));
        }

        # a negation after a complete value is no operator between two values
        foreach string text in (("@a !@t", "(@a) !@t", "first (@l) !@t", "abs(@a) !@t")) {
            assertThrows("DPQL-PARSE-ERROR", \DataProvider::parseDpqlExpression(), text);
        }

        # the text is not repeated, and the diagnostic has its place
        string text = strmul("(", Limit + 1) + "@secret_name == 1" + strmul(")", Limit + 1);
        *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () { DataProvider::parseDpqlExpression(text); });
        assertEq(-1, (ex.desc ?? "secret_name").find("secret_name"));

        list<hash<DpqlDiagnostic>> diags = DataProvider::validateDpqlExpression(text, {});
        assertEq(("DPQL-E015",), map $1.code, diags);
        assertEq(1, diags[0].line);
        assertEq(Limit + 1, diags[0].column);
        assertEq("error", diags[0].severity);

        # the text is refused at the first operator inside too many others, and the rest of it isn't read
        foreach hash<auto> i in ((
            {"start": "", "op": "!", "end": "@a"},
            {"start": "", "op": "first ", "end": "@l"},
            {"start": "@l", "op": "[*]", "end": ""},
            {"start": "@l", "op": "{*}", "end": ""},
        )) {
            diags = DataProvider::validateDpqlExpression(i.start + strmul(i.op, Limit + 20) + i.end, {});
            assertEq(("DPQL-E015",), map $1.code, diags, i.op);
            assertTrue(diags[0].column <= i.start.size() + i.op.size() * (Limit + 1) + 1, i.op + ": place");
        }
    }

    siblingTest() {
        # the deepest operand counts, not the sum, whatever its place is
        string deep = strmul("abs(", Limit - 2) + "@a" + strmul(")", Limit - 2);
        string shallow = "abs(@a)";
        foreach string text in ((
            deep + " + " + deep + " == " + deep,
            shallow + " + " + deep + " == " + shallow,
            deep + " + " + shallow + " == " + shallow,
        )) {
            hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression(text);
            assertEq(DP_SEARCH_OP_EQ, exp.exp);
            # each of them is one level more
            foreach string t in (("!(" + text + ")", text + " && @t", "@t || " + text)) {
                *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () { DataProvider::parseDpqlExpression(t); });
                assertEq("DPQL-PARSE-ERROR", ex.err);
            }
        }
        # many deep operands of a chain
        string chain = foldl $1 + " && " + $2, (map "(" + deep + " > 0)", xrange(0, 10));
        assertEq(10, DataProvider::parseDpqlExpression(chain).args.size());
        # more operators beside each other than can be inside each other
        foreach string text in (("!@a", "(first @l) > 0", "@l[*] == 1", "@l{*} == 1", "(@a)", "abs(@a) > 0")) {
            chain = foldl $1 + " && " + $2, (map text, xrange(0, Limit + 2));
            assertEq(Limit + 2, DataProvider::parseDpqlExpression(chain).args.size(), text);
        }
    }

    #! Returns the number of levels of an expression, read from the expression itself
    private static int getLevels(auto exp) {
        if (!(exp instanceof hash<DataProviderExpression>)) {
            return 0;
        }
        int rv = 0;
        foreach auto arg in (exp.args) {
            rv = max(rv, DpqlLevelsBase::getLevels(arg));
        }
        return rv + 1;
    }

    #! Checks that the text for a size has as many levels as allowed, and that the text for the next one is refused
    private checkBoundary(string label, int size, code<string(int)> get) {
        auto exp;
        *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () {
            exp = DataProvider::parseDpqlExpression(get(size));
        });
        assertNothing(ex.desc, label + ": as many as allowed");
        assertEq(Limit, DpqlLevelsBase::getLevels(exp), label + ": levels");
        ex = DpqlLevelsBase::getError(sub () { DataProvider::parseDpqlExpression(get(size + 1)); });
        assertEq("DPQL-PARSE-ERROR", ex.err, label + ": one more");
        assertRegex(LimitText, ex.desc ?? "", label + ": the error names the limit");
    }

    formTest(int rest) {
        # X is the deep operand; the other operands are calls, so that the levels of each operand are compared
        foreach string form in (Forms) {
            # each of the two parts takes every other form, as each form takes a second or more in a debug build
            if ($# % 2 != rest) {
                continue;
            }
            code<string(int)> get = string sub (int n) {
                return replace(form, "X", strmul("abs(", n) + "@a" + strmul(")", n));
            };
            # the levels that the form adds, from an expression with a few levels
            int own = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(get(10))) - 10;
            assertTrue(own > 0, form);
            checkBoundary(form, Limit - own, get);
        }
    }

    shortFormTest() {
        foreach string form in (ShortForms) {
            code<string(int)> get = string sub (int n) { return strmul("!(", n) + form + strmul(")", n); };
            int own = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(form));
            assertTrue(own > 0, form);
            checkBoundary(form, Limit - own, get);
            # the same with the form at the end of the text
            get = string sub (int n) { return strmul("!", n) + form; };
            own = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(get(10))) - 10;
            checkBoundary(form + " at the end", Limit - own, get);
        }
        # accessors before a wildcard
        foreach string end in (("[*]", "{*}")) {
            code<string(int)> get = string sub (int n) { return "@l" + strmul("[0]", n) + end; };
            int own = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(get(10))) - 10;
            checkBoundary("accessors before " + end, Limit - own, get);
        }
    }

    accessorTest() {
        foreach hash<auto> i in (Accessors) {
            code<string(int)> get = string sub (int n) { return i.start + strmul(i.accessor, n); };
            int three = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(get(3)));
            int four = DpqlLevelsBase::getLevels(DataProvider::parseDpqlExpression(get(4)));
            assertEq(1, four - three, i.start + i.accessor + ": levels of an accessor");
            checkBoundary(i.start + i.accessor, Limit - three + 3, get);
        }
    }

    reuseTest() {
        DpqlParser parser();
        hash<string, string> bad = DpqlLevelsBase::getTexts(Limit + 1);
        hash<string, string> good = DpqlLevelsBase::getTexts(Limit);
        foreach string key in (keys good) {
            assertThrows("DPQL-PARSE-ERROR", LimitText, \parser.parse(), bad{key});
            assertEq(Type::Hash, parser.parse(good{key}).type(), key);
        }

        # an operator that stands before a value doesn't belong to the value that was read before it
        foreach string text in ("@a ! == 1", "(@a ! == 1)", "@a ! && @a") {
            assertThrows("DPQL-PARSE-ERROR", \parser.parse(), text);
        }
    }

    literalTest() {
        # a value has its own, smaller limit; the brackets do not count as levels of the expression
        foreach hash<string, string> i in (({"open": "(", "close": ",)"}, {"open": "{a=", "close": "}"})) {
            foreach int n in ((Limit, Limit + 1, 2 * Limit)) {
                *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () {
                    DataProvider::parseDpqlExpression("@l == " + strmul(i.open, n) + "1" + strmul(i.close, n));
                });
                assertEq("DPQL-PARSE-ERROR", ex.err);
            }
            hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression("@l == " + strmul(i.open, 20) + "1"
                + strmul(i.close, 20));
            assertEq(2, exp.args.size());
        }
    }

    #! Returns the value of an expression for the test record
    private static auto getValue(hash<DataProviderExpression> exp) {
        return AbstractDataProvider::evalGenericExpression({"a": 3, "f": 0.1, "t": True, "l": (1, 2), "s": "x"}, exp);
    }

    chainTest() {
        # each: the operator, the operands and the value
        hash<string, hash<auto>> chains = {
            "||": {"exp": DP_OP_OR, "op": string sub (int i) { return "@a == " + (i + 3 - ChainSize + 1); },
                "value": True},
            "&&": {"exp": DP_OP_AND, "op": string sub (int i) { return "@a != " + (i + 4); }, "value": True},
            "+": {"exp": DP_OP_PLUS, "op": string sub (int i) { return i.toString(); },
                "value": ChainSize * (ChainSize - 1) / 2},
            "*": {"exp": DP_OP_MULT, "op": string sub (int i) { return i == ChainSize - 1 ? "@a" : "1"; }, "value": 3},
        };
        foreach hash<auto> i in (chains.pairIterator()) {
            code<string(int)> op = i.value.op;
            string text = foldl $1 + " " + i.key + " " + $2, (map op($1), xrange(0, ChainSize));
            hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression(text);
            assertEq(i.value.exp, exp.exp, i.key);
            assertEq(ChainSize, exp.args.size(), i.key);
            assertEq(i.value.value, DpqlLevelsBase::getValue(exp), i.key + ": value");
            # the text, the transport format and the description need no more levels
            assertEq(exp, DataProvider::parseDpqlExpression(DataProvider::serializeDpqlExpression(exp)),
                i.key + ": text");
            assertEq(exp, DataProvider::deserializeExpressionFromJson(DataProvider::serializeExpressionToJson(exp)),
                i.key + ": transport");
            assertGt(ChainSize, DataProvider::renderExpression(exp).size(), i.key + ": description");
        }
    }

    chainFormTest() {
        hash<DataProviderFieldReference> a = <DataProviderFieldReference>{"field": "a"};
        code<hash<DataProviderExpression>(string)> e = hash<DataProviderExpression> sub (string op) {
            return <DataProviderExpression>{"exp": op, "args": argv};
        };
        hash<string, auto> forms = {
            "@a + 1 + 2": e(DP_OP_PLUS, a, 1, 2),
            "@a * 1 * 2 * 3": e(DP_OP_MULT, a, 1, 2, 3),
            "@a - 1 - 2": e(DP_OP_MINUS, e(DP_OP_MINUS, a, 1), 2),
            "@a / 1 / 2": e(DP_OP_DIV, e(DP_OP_DIV, a, 1), 2),
            "@a + 1 - 2 + 3 + 4": e(DP_OP_PLUS, e(DP_OP_MINUS, e(DP_OP_PLUS, a, 1), 2), 3, 4),
            "@a + 1 * 2 * 3 + 4": e(DP_OP_PLUS, a, e(DP_OP_MULT, 1, 2, 3), 4),
            # the author's parentheses are kept
            "@a + (1 + 2)": e(DP_OP_PLUS, a, e(DP_OP_PLUS, 1, 2)),
            "(@a + 1) + 2": e(DP_OP_PLUS, e(DP_OP_PLUS, a, 1), 2),
            # a list is one operand, wherever it is
            "@l + (1, 2) + (3, 4)": e(DP_OP_PLUS, <DataProviderFieldReference>{"field": "l"}, (1, 2), (3, 4)),
            "(1, 2) + @a + 3": e(DP_OP_PLUS, (1, 2), a, 3),
        };
        foreach hash<auto> i in (forms.pairIterator()) {
            assertEq(i.value, DataProvider::parseDpqlExpression(i.key), i.key);
        }
    }

    chainValueTest() {
        # a chain has the value of the same operands grouped from the left, also where the order matters
        foreach string op in (("+", "*")) {
            foreach list<string> ops in ((
                ("@f", "0.2", "0.3"),
                ("1e16", "1.0", "-1e16"),
                ("1", "2", "@s"),
                ("@s", "1", "2"),
                ("@s", "@missing", "1"),
                ("@missing", "@a", "1"),
                ("@l", "3", "(4, 5)"),
                ("9223372036854775807", "1", "1.0"),
            )) {
                string chain = foldl $1 + " " + op + " " + $2, ops;
                string grouped = sprintf("(%s %s %s) %s %s", ops[0], op, ops[1], op, ops[2]);
                assertEq(DpqlLevelsBase::getValueText(grouped), DpqlLevelsBase::getValueText(chain), chain);
            }
        }
    }

    #! Returns the value of a text with its type, or its error
    private static string getValueText(string text) {
        try {
            auto v = DpqlLevelsBase::getValue(DataProvider::parseDpqlExpression(text));
            return sprintf("%s %y", v.fullType(), v);
        } catch (hash<ExceptionInfo> ex) {
            return "error: " + ex.err;
        }
    }

    #! Returns an expression with the given number of levels
    private static hash<DataProviderExpression> getExpression(int n) {
        auto rv = <DataProviderFieldReference>{"field": "a"};
        for (int i = 0; i < n; ++i) {
            rv = <DataProviderExpression>{"exp": DP_FUNC_ABS, "args": (rv,)};
        }
        return cast<hash<DataProviderExpression>>(rv);
    }

    #! Returns the transport format of an expression with the given number of levels
    private static hash<auto> getTransport(int n) {
        hash<auto> rv = {"field": "a"};
        for (int i = 0; i < n; ++i) {
            rv = {"exp": DP_FUNC_ABS, "args": (rv,)};
        }
        return rv;
    }

    hashTest() {
        hash<string, AbstractDataField> fields = {
            "a": new QoreDataField({"name": "a", "type": AbstractDataProviderType::get(IntType)}),
        };
        hash<auto> pushable = map {$1: {"code": True}}, keys DataProviderGenericExpressions;
        code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> ref =
            *hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> r) { return r; };
        # each: the error and the call
        hash<string, hash<auto>> calls = {
            "text": {"err": "DPQL-SERIALIZE-ERROR", "call": sub (int n) {
                DataProvider::serializeDpqlExpression(DpqlLevelsBase::getExpression(n));
            }},
            "transport": {"err": "EXPRESSION-SERIALIZE-ERROR", "call": sub (int n) {
                DataProvider::serializeExpressionToJson(DpqlLevelsBase::getExpression(n));
            }},
            "transport of an argument": {"err": "EXPRESSION-SERIALIZE-ERROR", "call": sub (int n) {
                DataProvider::serializeExpressionArgToJson(DpqlLevelsBase::getExpression(n));
            }},
            "from transport": {"err": "EXPRESSION-DESERIALIZE-ERROR", "call": sub (int n) {
                DataProvider::deserializeExpressionFromJson(DpqlLevelsBase::getTransport(n));
            }},
            "argument from transport": {"err": "EXPRESSION-DESERIALIZE-ERROR", "call": sub (int n) {
                DataProvider::deserializeExpressionArgFromJson(DpqlLevelsBase::getTransport(n));
            }},
            "description": {"err": "INVALID-EXPRESSION", "call": sub (int n) {
                DataProvider::renderExpression(DpqlLevelsBase::getExpression(n));
            }},
            "verification": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::verifyGenericExpression(DpqlLevelsBase::getExpression(n));
            }},
            "verification for a role": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::verifyExpression(ER_All, DataProviderGenericExpressions, -1,
                    AbstractDataProviderTypeMap."any", DpqlLevelsBase::getExpression(n));
            }},
            "split": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::splitPushdownableExpression(DpqlLevelsBase::getExpression(n), pushable);
            }},
            "split with field names": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::splitPushdownableExpression(DpqlLevelsBase::getExpression(n), pushable, ref);
            }},
            "split of a conjunction": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                hash<DataProviderExpression> exp = DpqlLevelsBase::getExpression(1);
                while (--n) {
                    exp = <DataProviderExpression>{"exp": DP_OP_AND, "args": (exp, True)};
                }
                AbstractDataProvider::splitPushdownableExpression(exp, pushable);
            }},
            "what can be pushed down": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::expressionPushdownable(DpqlLevelsBase::getExpression(n), pushable);
            }},
            "translation": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                AbstractDataProvider::translateFieldReferences(DpqlLevelsBase::getExpression(n), ref);
            }},
            "type": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                ExpressionTypes::getType(DpqlLevelsBase::getExpression(n));
            }},
            "type given by a parser": {"err": "DATA-PROVIDER-EXPRESSION-ERROR", "call": sub (int n) {
                (new DpqlParser()).inferExpressionReturnType(DpqlLevelsBase::getExpression(n));
            }},
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            code c = i.value.call;
            *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(sub () { c(Limit); });
            assertNothing(ex.desc, i.key + ": as many as allowed");
            ex = DpqlLevelsBase::getError(sub () { c(Limit + 1); });
            assertEq(i.value.err, ex.err, i.key + ": one more");
            assertRegex(LimitText, ex.desc ?? "", i.key + ": the error names the limit");
        }

        DpqlParser parser();
        assertEq((), parser.validate(DpqlLevelsBase::getExpression(Limit), fields));
        assertEq(("DPQL-E015",), map $1.code, parser.validate(DpqlLevelsBase::getExpression(Limit + 1), fields));
        assertEq(0, (select parser.validateSearchExpression(DpqlLevelsBase::getExpression(Limit), {}),
            $1.code == "DPQL-E015").size());
        assertEq(("DPQL-E015",), map $1.code, parser.validateSearchExpression(
            DpqlLevelsBase::getExpression(Limit + 1), {}));

        # the deepest argument counts, whatever its place is, and wide expressions are no deeper
        foreach int pos in (xrange(0, 3)) {
            list<auto!> args = (1, 2, 3);
            args[pos] = DpqlLevelsBase::getTransport(Limit);
            assertThrows("EXPRESSION-DESERIALIZE-ERROR", LimitText, \DataProvider::deserializeExpressionFromJson(),
                {"exp": DP_OP_PLUS, "args": args});
        }
        # an argument that is not in a list
        assertThrows("EXPRESSION-DESERIALIZE-ERROR", LimitText, \DataProvider::deserializeExpressionFromJson(),
            {"exp": DP_FUNC_ABS, "args": DpqlLevelsBase::getTransport(Limit)});
        assertEq(ChainSize, DataProvider::deserializeExpressionFromJson({"exp": DP_OP_PLUS,
            "args": map DpqlLevelsBase::getTransport(1), xrange(0, ChainSize)}).args.size());
    }

    roundTripTest() {
        foreach hash<auto> i in (DpqlLevelsBase::getTexts(Limit).pairIterator()) {
            hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression(i.value);
            assertEq(exp, DataProvider::parseDpqlExpression(DataProvider::serializeDpqlExpression(exp)), i.key);
            assertEq(exp, DataProvider::deserializeExpressionFromJson(DataProvider::serializeExpressionToJson(exp)),
                i.key + ": transport");
        }

        # an expression that did not come from a text can be written as text, whatever its operators are
        hash<string, code<hash<DataProviderExpression>(auto)>> outer = {
            "negated sum": hash<DataProviderExpression> sub (auto e) {
                return <DataProviderExpression>{"exp": DP_SEARCH_OP_NOT,
                    "args": (<DataProviderExpression>{"exp": DP_OP_PLUS, "args": (1, e)},)};
            },
            "list operator": hash<DataProviderExpression> sub (auto e) {
                return <DataProviderExpression>{"exp": DP_OP_MAP,
                    "args": (<DataProviderExpression>{"exp": DP_OP_PLUS, "args": (1, e)}, (1, 2))};
            },
            "comparison": hash<DataProviderExpression> sub (auto e) {
                return <DataProviderExpression>{"exp": DP_SEARCH_OP_EQ,
                    "args": (<DataProviderExpression>{"exp": DP_OP_AND, "args": (True, e)}, 2)};
            },
            # written as a call, as the text of its second operand starts with a parenthesis
            "comparison with an operator word": hash<DataProviderExpression> sub (auto e) {
                return <DataProviderExpression>{"exp": "like",
                    "args": (1, <DataProviderExpression>{"exp": DP_OP_OR, "args": (e, True)})};
            },
            "alternative": hash<DataProviderExpression> sub (auto e) {
                return <DataProviderExpression>{"exp": DP_OP_AND,
                    "args": (<DataProviderExpression>{"exp": DP_OP_OR, "args": (e, True)}, True)};
            },
        };
        foreach hash<auto> i in (outer.pairIterator()) {
            code<hash<DataProviderExpression>(auto)> c = i.value;
            auto exp = <DataProviderFieldReference>{"field": "a"};
            for (int n = 0; n < Limit / 2; ++n) {
                exp = c(exp);
            }
            string text = DataProvider::serializeDpqlExpression(cast<hash<DataProviderExpression>>(exp));
            assertEq(exp, DataProvider::parseDpqlExpression(text), i.key);
        }
    }

    #! Runs code in a thread with the given stack size and returns its error
    private static *hash<auto> runInThread(int size, code<nothing()> c) {
        int old = get_default_thread_stack_size();
        set_default_thread_stack_size(size);
        on_exit set_default_thread_stack_size(old);
        Queue q();
        background sub () {
            *hash<ExceptionInfo> ex = DpqlLevelsBase::getError(c);
            q.push(ex ? {"err": ex.err, "desc": ex.desc} : {});
        }();
        *hash<auto> rv = q.get();
        return rv ? rv : NOTHING;
    }

    smallStackTest() {
        # the text is refused with an ordinary error before the stack ends, and the thread goes on
        string text = DpqlLevelsBase::getTexts(Limit).calls;
        *hash<auto> ex = DpqlLevelsBase::runInThread(SmallStack, sub () { DataProvider::parseDpqlExpression(text); });
        assertEq("DPQL-PARSE-ERROR", ex.err);
        # with the default size, a thread reads it
        assertNothing(DpqlLevelsBase::runInThread(get_default_thread_stack_size(), sub () {
            DataProvider::parseDpqlExpression(text);
        }));
        # a text beyond the limit is refused with the error for the limit
        string bad = strmul("(", Limit + 1);
        ex = DpqlLevelsBase::runInThread(get_default_thread_stack_size(), sub () {
            DataProvider::parseDpqlExpression(bad);
        });
        assertRegex(LimitText, ex.desc ?? "");
    }
}
