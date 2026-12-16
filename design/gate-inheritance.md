# Inheritance of user-defined gates

Since Qore 3.0 a class uses the user-defined `memberGate()`, `methodGate()` and `memberNotification()` methods of its
parent classes when it declares none of its own (qore#9375).  Before, only the builtin `memberGate()` of a builtin
class was inherited (`design/builtin-member-write-gates.md`).

## Model

The gates of a class are the pointers `memberGate`, `methodGate` and `memberNotification` of `qore_class_private`,
which every parse-time check (`parseHasMemberGate()`, `parseHasMethodGate()`, `parseCheckMemberAccess()`) and every
run-time path (member reads and slices, `evalMemberGate()`, `evalMethodGate()`, `execMemberNotification()`) reads.
Inheritance sets these pointers in the subclass to the parent's method objects, so no lookup path changes:

- `checkAssignSpecialIntern()` sets a pointer to the class's own gate when the method is added.
- `inherit_user_gates()` (`lib/QoreClass.cpp`), called for each parent class in declaration order with
  `inherit_builtin_member_gates()` from `BCNode::initialize()` (source classes) and `parseCommit()` (AOT classes),
  sets a pointer that is still null to the gate that the parent has for its subclasses, unless the class declares a
  gate of the kind (`parseHasOwnGate()`, also an abstract or pending one) or was declared with
  `%broken-gate-inheritance`.  The first parent wins, as in method resolution.
- `getInheritableGate()` is the gate that a class has for its subclasses: its own gate unless it is `private:internal`,
  otherwise `parent_gates[kind]`, the first gate of a parent class reached through a parent that the class does not
  inherit with `private:internal`.  `parent_gates` is filled whether or not the class uses an inherited gate itself,
  so a subclass finds a gate through a parent declared with `%broken-gate-inheritance`, as it would find the method.
- A `private` gate is inherited; a `private:internal` gate is used by its own class only (its subclasses fall
  through to the gates of its parents); a class inherited with `private:internal` gives its gates to the class that
  inherits it, not to that class's subclasses.
- A `final` gate cannot be replaced by a subclass that would inherit it (`qore_method_private::parseCheckFinalGate()`).
  The generic final and `@override` checks skip special methods (`is_special_method_name()`), so `@override` stays
  refused on gates.
- A gate method has no inheritance list (`has_ancestor_list()`): calling it runs its own variant only.  The AOT
  deserializer (`QoreAOTBinaryDeserializer::commitClassesPrepare()`) skips the gates as `initializeHierarchy()` does;
  before, a class loaded from compiled code whose own gate is `private:internal` called the gate of a parent class for
  a read from outside the class instead of refusing the call as the source does.

## %broken-gate-inheritance

`QoreParseOptions::BROKEN_GATE_INHERITANCE` (bit 91) is a free compatibility option in
`modernIncompatibleOptions()`.  `QoreParseClass` records it on the class when the class is declared
(`qore_class_private::broken_gate_inheritance`), so the class keeps it in every Program that uses, subclasses or
imports it: the class copy constructor copies it.  The option of a subclass decides only whether the subclass itself
inherits.  With the option, gates cannot be declared `final`.  As `%modern` refuses it, code with the option is legacy
code, which runs in the AST interpreter only: the compiled execution modes and qcc require `%modern`, so AOT images
never have a class declared with it and record nothing for it.

## Program class copies

A class copied into a child Program (`qore_class_private(const qore_class_private&, ...)`) keeps the inherited
pointers of the original first; `resolveCopy()` replaces them with the gates of the copies of its parent classes once
those are resolved.  A class imported with `Program::importClass()` keeps the original parents, whose method objects
the copy's base class list keeps alive.

## Tests

`examples/test/qore/classes/inherited-gates/` (`inherited-gates.qtest`: all execution modes, the IR tier and qcc;
`gate-inheritance-option.qtest`: the option, `%modern` consistency, the per-class model and Program copies).
