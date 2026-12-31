# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

#! Rows for the rule about single values and lists, for the tests of AsyncApi and OpenApi3
/** A single value is made a list only if no alternative accepts it as it is, also in a property or an element.  After
    a conversion every member of an "allOf" accepts the result.
*/
class SchemaRuleRows {
    public {
        #! The result of a value that is refused
        const Refused = "refused";

        const Text = {"type": "string"};
        const Integer = {"type": "integer"};
        const Array = {"type": "array"};
        const Object = {"type": "object"};
        const Day = {"type": "string", "format": "date"};
        const Texts = {"type": "array", "items": Text};
        const Integers = {"type": "array", "items": Integer};
        const Lists = {"type": "array", "items": Array};
        const TextLists = {"type": "array", "items": Texts};
        const IntegerLists = {"type": "array", "items": Integers};

        const NoTexts = {"type": "array", "items": {"not": Text}};
        const NoObjects = {"type": "array", "items": {"not": Object}};
        const NoLists = {"type": "array", "items": {"not": Array}};
        const NeedY = {"type": "array", "items": {"not": {"required": ("y",)}}};
        const NeedD = {"type": "array", "items": {"not": {"required": ("d",)}}};
        const NoIntegers = {"type": "array", "items": {"not": Integer}};

        const D = {"d": "D"};

        #! Makes a list of the property "p"
        const ListOfP = {"type": "object", "oneOf": ({"type": "object", "properties": {"p": Array}},)};

        #! Accepts a text for one of the properties "p" and "q", and a list for the other one
        const ChoiceOfQ = {"type": "object", "anyOf": (
            {"type": "object", "properties": {"p": Text, "q": Array}},
            {"type": "object", "properties": {"p": Array, "q": Text}},
        )};

        #! A "not" that no value of the rows matches
        const Harmless = {"not": {"const": "no such value"}};

        #! The name, the schema, the value, the value with its lists or Refused, and the result in OpenApi3 if it differs
        /** The result is the same for a value that is sent and for one that is received.  In OpenApi3 no alternative of
            the type \c array takes a single value.
        */
        const Rows = (
            # the rule itself
            ("list or text", {"anyOf": (Texts, Text)}, "x", "x"),
            ("text or list", {"anyOf": (Text, Texts)}, "x", "x"),
            ("exactly one, text first", {"oneOf": (Text, Texts)}, "x", "x"),
            ("exactly one, list first", {"oneOf": (Texts, Text)}, "x", "x"),
            ("text and list", {"allOf": (Text, Texts)}, "x", Refused),
            ("list and text", {"allOf": (Texts, Text)}, "x", Refused),
            ("only a list", {"anyOf": (Texts,)}, "x", ("x",), Refused),

            # a list and a list of lists: which value a "not" of the elements is asked for
            ("r1", {"anyOf": (NoTexts, IntegerLists)}, "a", Refused),
            ("r1, other order", {"anyOf": (IntegerLists, NoTexts)}, "a", Refused),
            ("r2", {"anyOf": (NoObjects, IntegerLists)}, D, Refused),
            ("r2, other order", {"anyOf": (IntegerLists, NoObjects)}, D, Refused),
            ("r3", {"anyOf": (NoTexts, TextLists)}, "a", (("a",),), Refused),
            ("r3, other order", {"anyOf": (TextLists, NoTexts)}, "a", (("a",),), Refused),
            ("r4", {"oneOf": (NoLists, TextLists)}, "a", Refused),
            ("r4, other order", {"oneOf": (TextLists, NoLists)}, "a", Refused),
            ("r5", {"anyOf": (NeedY, IntegerLists)}, D, (D,), Refused),
            ("r5, other order", {"anyOf": (IntegerLists, NeedY)}, D, (D,), Refused),
            ("r6", {"anyOf": (NeedD, IntegerLists)}, D, Refused),
            ("r6, other order", {"anyOf": (IntegerLists, NeedD)}, D, Refused),
            # the value is a list already
            ("r8", {"anyOf": (NoTexts, IntegerLists)}, ("a",), Refused),
            ("r8, other order", {"anyOf": (IntegerLists, NoTexts)}, ("a",), Refused),
            ("r9", {"anyOf": (NoTexts, TextLists)}, ("a",), (("a",),)),
            ("r9, other order", {"anyOf": (TextLists, NoTexts)}, ("a",), (("a",),)),
            # the first list accepts the value as it is; only the other one would have to convert the element
            ("r10", {"oneOf": (NoLists, TextLists)}, ("a",), ("a",)),
            ("r10, other order", {"oneOf": (TextLists, NoLists)}, ("a",), ("a",)),

            # a composition in the elements that has not decided yet: their "not" is asked for the element as it is
            ("a not beside alternatives of the elements", {"anyOf": (Integer, {
                "type": "array", "items": {"anyOf": (Integers, Text), "not": Array},
            })}, "a", ("a",), Refused),
            ("a not beside alternatives of the elements, exactly one", {"anyOf": (Integer, {
                "type": "array", "items": {"oneOf": (Text, Integers), "not": Array},
            })}, "a", ("a",), Refused),

            ("a not beside the alternatives of the same schema", {
                "anyOf": (Integer, Texts), "not": Text,
            }, "a", ("a",), Refused),
            ("a not beside the alternatives, which matches the list", {
                "anyOf": (Integer, Texts), "not": Array,
            }, "a", Refused),

            # two properties, and a later choice that depends on both of them
            ("r11", {
                "oneOf": ({"type": "object", "properties": {"p": NoLists,
                    "q": {"anyOf": (Integers, {"not": Array})}}},),
                "anyOf": ({"type": "object", "properties": {"p": Array, "q": Text}},),
            }, {"p": "a", "q": "b"}, {"p": ("a",), "q": "b"}),

            # a member of an "allOf" converts a property, and another one refuses the result
            ("r13b", {"allOf": (
                {"type": "object", "oneOf": ({"type": "object", "properties": {"p": NoIntegers}},)},
                {"type": "object", "oneOf": ({"type": "object", "properties": {"p": Day}},)},
            )}, {"p": "2020-01-01"}, Refused),
            ("r13b, other order", {"allOf": (
                {"type": "object", "oneOf": ({"type": "object", "properties": {"p": Day}},)},
                {"type": "object", "oneOf": ({"type": "object", "properties": {"p": NoIntegers}},)},
            )}, {"p": "2020-01-01"}, Refused),
            # the type of the schema itself is asked after the list was made
            ("text with a list in an alternative", {"type": "string", "oneOf": ({"allOf": (Array,)},)}, "a", Refused),

            # a "not" that nothing matches changes no result
            ("a text that is a list, or an integer", {"type": "object", "properties": {
                "k": {"anyOf": ({"allOf": (Text, Texts)}, Integer)}}}, {"k": "abc"}, Refused),
            ("the same with a not", {"type": "object", "properties": {
                "k": {"anyOf": ({"allOf": (Text + Harmless, Texts)}, Integer)}}}, {"k": "abc"}, Refused),
            ("two objects that fit", {"oneOf": (
                {"type": "object", "properties": {"k": {"oneOf": (Text, Texts)}}},
                {"type": "object", "properties": {"k": Text}},
            )}, {"k": "x"}, Refused),
            ("the same with a not in one of them", {"oneOf": (
                {"type": "object", "properties": {"k": {"oneOf": (Text + Harmless, Texts)}}},
                {"type": "object", "properties": {"k": Text}},
            )}, {"k": "x"}, Refused),

            # a "oneOf" and an "anyOf" beside each other: the value has to meet both of them, and the list that the
            # "oneOf" makes stays as it is for the "anyOf"
            ("r12", {
                "oneOf": ({"type": "object", "properties": {"p": NoTexts, "q": {"anyOf": ({"not": Array}, Array)}}},),
                "anyOf": (
                    {"type": "object", "properties": {"p": Text, "q": Array}},
                    {"type": "object", "properties": {"p": Array, "q": Text}},
                    {"type": "object", "properties": {"p": Lists, "q": Array}},
                ),
            }, {"p": "a", "q": "b"}, Refused),
            # the list that the first composition makes decides which alternative of the next one is taken
            ("a list for a later choice", ListOfP + ChoiceOfQ, {"p": "a", "q": "b"}, {"p": ("a",), "q": "b"}),
            ("the same in two members", {"allOf": (ListOfP, ChoiceOfQ)}, {"p": "a", "q": "b"},
                {"p": ("a",), "q": "b"}),
            ("the same in a property", {
                "type": "object",
                "oneOf": ({"type": "object", "properties": {"k": ListOfP}},),
                "properties": {"k": ChoiceOfQ},
            }, {"k": {"p": "a", "q": "b"}}, {"k": {"p": ("a",), "q": "b"}}),
            ("the same in an element", {
                "allOf": ({"type": "array", "items": ListOfP}, {"type": "array", "items": ChoiceOfQ}),
            }, ({"p": "a", "q": "b"},), ({"p": ("a",), "q": "b"},)),
            ("the same in the elements of the schema itself", {
                "type": "array",
                "oneOf": ({"type": "array", "items": ListOfP},),
                "items": ChoiceOfQ,
            }, ({"p": "a", "q": "b"},), ({"p": ("a",), "q": "b"},)),
            ("a list for a later choice, which needs a list, too", ListOfP + {"anyOf": (
                {"type": "object", "properties": {"p": Text, "q": Array}},
                {"type": "object", "properties": {"p": Array, "q": {"type": "array", "items": Text}}},
            )}, {"p": "a", "q": "b"}, {"p": ("a",), "q": ("b",)}),
            ("text, and a list beside it", {"oneOf": (Text,), "anyOf": (Array,)}, "a", Refused),
            ("list, and a text beside it", {"oneOf": (Array,), "anyOf": (Text,)}, "a", Refused),
        );
    }
}
