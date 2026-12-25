# Optional common type folding

Copyright (C) 2026 Qore Technologies, s.r.o.

`QoreTypeInfo::matchCommonType()` retains an existing common type when that type
already contains the next type. Its subset check works in both operand orders
before rejecting incompatible types with multiple return alternatives. Additional
`NOTHING` values leave an already optional common type intact.

For example, combining `*hash<Identity>` with `hash<Identity>` retains
`*hash<Identity>`, whether the optional type occurs first or second. A list
containing an identity, `NOTHING`, and another identity therefore keeps a usable
optional hash element type. It does not degrade to `list<auto>` and then fail a
method taking `list<*hash<Identity>>`.

Retaining the optional type makes a two-`NOTHING` literal behave like a one-`NOTHING`
literal: `{"a": string, "b": NOTHING, "c": NOTHING}` is `hash<string, *string>`, where the
second `NOTHING` used to reach the "multiple return alternatives" path and collapse the whole
literal to `auto`. Code that built a container from string-ish values and then added a hash or
a list under a new key was therefore only ever working by accident; the declaration for a
container that genuinely holds mixed types is `hash<auto!>` / `list<auto!>`, which does not
narrow. A plain `hash<auto>` still narrows to the element type of the value assigned to it.

The generic hash-field map specialization (`MapHashKeyValue`) infers its result's common
element type from the actual values. It collects into an unconstrained list and
publishes the inferred type after the loop, matching the AST map's value-type
tracking. If the values have no common type, or if there are none, the result has the
declared type of the key's value, which the instruction gets as an empty list of that
type. Type comparison is incremental, so the operation remains linear and
requires no second pass. The IR interpreter and JIT/AOT call the same helper;
its partial result is reference-managed, and its loop checks cancellation.
Each element is read as `$1.key` reads it (`qore_rt_hash_key_access_impl()`): the key of a hash,
the member of an object (through its `memberGate()` if it has one, and the target of a weak
reference), and `NOTHING` for any other value (`MapObjectSource.qtest`).

`MapHashKeyInt` is the form for hashes whose value type is exactly `int`; other types with int values
(`softint`, `timeout`) take the form above, as an empty list has their own type. Its values are ints and
`NOTHING` for each key without a value, so it only counts the values: the result is a `list<int>`,
a `list<nothing>`, or else a `list<*int>`, which is also the type for an empty source.
`examples/test/ir/MapKeyResultType.qtest` checks the types of both forms with fixed values.

A source that is neither a list nor an iterator is a single value: the result is the value of the
expression as it is, neither checked for the declared type nor converted. If the type of the source is not known when
the code is compiled, the loop still holds the value in a list for a moment. That list gets the declared type only
if the source is a collection (`IsCollectionType`, `qore_ir_set_collection_result_type()`), and the types of
the values are folded only then (`examples/test/ir/MapSingleValue.qtest`).

The change does not allow
unrelated hash declarations through typed argument validation, or coerce mixed
values into the first element's type. The common-type comparison itself introduces
no allocation or shared mutable state.

`examples/test/ir/OptionalMapTypeFolding.qtest` runs the companion fixture in AST,
IR and JIT modes and as a source-stripped AOT executable. Cases include optional
hash, integer and list values, empty input, leading/middle/trailing `NOTHING`,
iterator maps, map-select, either operand order and unrelated declarations.
Top-level maps exercise synchronous JIT compilation, heterogeneous results and
cleanup after an invalid hash member following a successfully mapped item.

The native companion enters the map helper with cancellation already pending.
It checks the exact `THREAD-CANCELLED` error after partial construction, clears
cancellation, and verifies a subsequent 205-item map succeeds. Both normal and
checked append paths run, without timing or scheduling dependencies.
