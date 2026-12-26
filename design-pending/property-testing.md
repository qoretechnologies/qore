# Property-Based Testing in QUnit

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Accepted on 2026-12-26 for Qore 3.1 (qore#10167); not implemented. A prototype was run. Section 9 has the decisions.

**Reviews:** two independent reviews of draft 1, both "agree with changes"; both reviewers agree with draft 2.

## 1. Summary

A normal test gives one input and the expected result. A property test states what must be true for **every** input, and
QUnit makes a hundred inputs, tries them, and reduces a failing one to a small case that still fails:

```qore
%requires QUnit
%requires PropertyGen

addTestCase("yaml round trip", sub () {
    assertProperty("ints", bool sub (int i) { return parse_yaml(make_yaml(i)) === i; }, PropertyGen::ints());
});
```

This finds cases that nobody thought of. It is common in other languages (QuickCheck, Hypothesis, proptest).

## 2. Does it find anything in Qore?

A prototype of 60 lines in Qore was run with 20 properties of functions of Qore 3.0.0, up to 1500 inputs each, in 0.8
seconds for all. It found two errors, for which there was no issue:

|!Reduced input|!Error
|`-144115188075855872`|`parse_yaml()` returns a `number`, not an `int`, for negative integers with 18 digits
|`""`|`gzip("")` returns an empty `binary`, which `gunzip_to_string()` then refuses

Four other failures were not errors: a rounded text form of floats and numbers, which is intended, and a wrong property
of mine. This is typical: a property test also shows what the author did not know about the function.

With planted errors, the prototype reduced a list of 12 numbers to `[500]`, which is the smallest case, and a list of
five to `[1, 1]`, where `[0, 0]` is the smallest.

## 3. Reducing a failing input

There are two ways to reduce:

- *By type:* for each type, a function gives simpler values. The rules of the generator are lost: a list of even numbers
  can be reduced to an odd one, unless the author writes such a function also.
- *By the choices* (as Hypothesis does): a generator takes all its decisions as numbers from a source. A test case is
  the list of these numbers. QUnit removes and lowers numbers, and runs the **same generator** on the new list. So every
  reduced input is one that the generator can make, and authors write nothing for it.

The proposal is the second way. The prototype does it in about 25 lines.

A reduced input counts only if it fails in the same way: the same assertion, or the same exception code raised at the
same place. Otherwise a different error could replace the first one. The number of tries is limited. The result is a
*small* input, not always the smallest. At the end it is run once more; if it does not fail then, the output says that
the property does not always give the same result.

## 4. Generators

A generator is an object of a class of the module or a `code` that takes the source:

|!Generator|!Values
|`ints(min, max)`, `floats()`, `numbers()`, `bools()`|numbers, with limits like 0, -1, the largest and smallest `int`, and powers of 2 more often
|`strings()`|short strings with quotes, line breaks, characters of 1 to 4 bytes
|`binaries()`, `dates()`, `relativeDates()`|also time zones and changes of daylight saving time
|`lists(g)`, `hashes(k, v)`, `oneOf(g, ...)`, `pick(list)`, `optional(g)`|made of others
|`enums(E)`, `typed(T)`|from an enum, a hashdecl or a type, with the `reflection` module
|`map(g, code)`, `filter(g, code)`|changed or limited

The source gives numbers of the full range of `int`. A generator that refuses too many values (`filter()`) ends with an
error that says so, and errors in a generator are not failures of the property.

If the parameter types of the property are known, `assertProperty()` can choose the generators itself. Generators can
only be left out for simple types and hashdecls.

## 5. In QUnit

- **`assertProperty(name, property, generators...)`** in class `Test`. The property returns `False` or raises an
  exception if it is not true; it can also use the other assertions.
- **One result.** The assertions of QUnit count, print and share one exception code for all failures. So a trial runs in
  a mode of its own, where they do none of this and tell only whether and where they failed. `assertProperty()` reports
  one result, in the text and in JUnit form. `testSkip()` in a property skips the test case.
- **Same inputs each time.** The seed is made from the name of the test case and of the assertion, so a test in CI does
  not fail by chance. The rule for the seed and the random numbers is part of the documentation and the same on all
  platforms.
- **More inputs when wanted:** `--property-runs=10000` and `--property-seed=random`, for a run at night. The seed is
  printed.
- **A failure prints** the reduced input as Qore code, the first failing input, the error, and the option that repeats
  it: `--property-replay=<text>`. The text names the test case and the assertion and has a version; it is valid only
  until the generators of the test are changed. The author should add the reduced input as a normal test:
  `assertProperty()` takes a list of examples that are always tried first.
- **Default:** 100 inputs. There is no limit of time by default, as a slow host would then test less than a fast one. A
  limit can be given. A property that hangs is ended by the time limit of the whole test, as today; the input is written
  to a file in the directory of the test before each trial if an option asks for it.

## 6. For Qore's own tests

This is where it helps at once. The good candidates are pairs of functions (make and parse, encode and decode, compress
and uncompress), and functions with a simple rule (sort, splice, dates).

A second use is **the same result in all execution modes**: the same inputs in child processes with `--exec-mode=ast`,
`ir` and `jit`, where all must print the same. `examples/test/ExecModeHarness.qm` can do this. Making random *programs*,
not only random *values*, would test the compiler better, but it is a project of its own.

## 7. Limits

- It does not replace normal tests: a property that repeats the code under test proves nothing.
- Code with side effects (files, databases) is slow and hard to reduce.
- Sequences of calls on an object ("open, write, close in any order") are a useful extension, but not in the first
  version.
- The `rand()` function of Qore is not used, as its state is shared by the whole process. The source has its own.

## 8. Phases and tests

|!Phase|!Content|!Done when
|1|module `PropertyGen`, `assertProperty()`, reduction, options|the planted errors are reduced to the known smallest case
|2|tests for pairs of functions in `examples/test`, also in all execution modes|the two errors of section 2 are found by them
|3|generators from hashdecls; sequences of calls|used in a real test

**Tests:** the same seed gives the same inputs in all execution modes and on all platforms; reduction ends when a
property is slow or fails only sometimes; the counts and the output in text and JUnit form; two assertions that fail for
different inputs; `testSkip()`; a wrong or old text for `--property-replay`; generators that can make no value; the full
range of `int`.

All of it is Qore code; no change in the language or in libqore is needed.

## 9. Decisions

|!#|!Question|!Decision
|1|Reduce by the choices (section 3)?|yes
|2|The same inputs in each run by default?|yes, random on request
|3|Own module `PropertyGen`, used by QUnit?|yes, so that other code can use it
|4|When?|phases 1 and 2 in 3.1

## 10. Not checked

- Exact repeatability in all execution modes and platforms.
- Reduction of large inputs; the prototype has simple rules and missed one smallest case.
- The mode for trials in QUnit; the prototype does not use QUnit.
