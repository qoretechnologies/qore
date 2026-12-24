# Background expressions in the compiled tiers

The `background` operator evaluates its whole expression in the new thread, in every execution mode (issue #5482):
the call's arguments and its target (the object of a method call, the expression giving a call reference), or any
other expression. What the expression takes from the code that starts the thread is evaluated when the thread starts:
its local and thread-local variables, the members of `self` it reads (`SelfVarrefNode`), find expressions, closures,
references and the implicit arguments (`$1`, `$$`, `$#`) of the starting code. An implicit argument of an operator in the expression that
binds its own (map, select, foldl, foldr, the hash forms of map and select, the streaming operators) is that
operator's and is evaluated in the new thread.

The AST interpreter implements this with `copy_value_and_resolve_lvar_refs()` (`lib/AbstractQoreNode.cpp`): the
expression is copied with those values substituted, and the new thread evaluates the copy (`do_op_background()`,
`lib/thread.cpp`). Every node that holds an expression must be copied there with its operands copied in turn: a node
returned as it is is evaluated by the new thread as written, and a local variable in it is not instantiated there
(`LVALUE-ERROR`, or no value at all for a closure-bound one). Besides the operators (`copyBackground()`), lists and
hashes, these are the calls, the `new` expressions (`NT_SCOPE_REF`: `ScopedObjectCallNode`, `NewHashDeclNode` and the
`NewComplex*Node` classes, whose copy constructors take the copied arguments) and object method references
(`ParseObjectMethodReferenceNode`; a reference to a method of `self` is evaluated in the new thread, which has no
object context, in every mode). The IR interpreter, the JIT and AOT-compiled code use a helper function lowered from
the expression.

## The helper

`QoreIRLowering::lowerBackground()` (`lib/QoreIRLowering.cpp`) emits a `BackgroundInt` instruction of kind
`QoreIRBackgroundKind::Helper` (`QoreIRBackgroundInstruction`, `include/qore/intern/QoreIR.h`):

- `helper_ir` is a compiler-private IR function lowered from the expression by a lowering of its own
  (`lowerBackgroundHelper()`); it returns the expression's value, which the new thread releases.
- `helper_params` are the helper's parameters, local variables that the new thread instantiates on its own local
  variable stack before calling the helper, as a call instantiates its parameters
  (`LocalVar::instantiateIntern()`); they are pre-instantiated locals of the helper. A parameter whose value is
  NOTHING is instantiated unassigned: the unboxed storage of an `int`, `float` or `bool` variable would take NOTHING
  as 0, and a variable without a value must have none in the new thread either.
- the operands are the parameters' values, evaluated by the starting code.

There is one rule for all values that the expression takes when the thread starts: each occurrence of a variable that is
not global, a member, an implicit argument or element of the starting code, a closure, a reference or a find expression
is a parameter of its own, and the starting code evaluates each one, once, in the order in which the AST interpreter does
(issue #9669). A find expression, or an index in a reference (`\l[f()]`), can change a value that is read before or after
it, so neither the order nor the number of evaluations can be left to the lowering of the helper.

- The helper is lowered from a copy of the expression, made by `copy_background_with_params()`
  (`lib/AbstractQoreNode.cpp`): the copy that the AST interpreter makes, with nothing evaluated, in which each of these
  values is a reference to its parameter. The order in which the copy is made is the order of the parameters. The copy
  keeps the types and the parse analysis of the expression, so the helper is compiled with the same typed operations. The
  instruction owns it (`helper_expr`), as the helper's instructions refer to its nodes.
- The parameters are synthetic locals owned by the instruction (`owned_params`, named `%background_<helper>_<n>`, which is
  not a Qore identifier and so never collides with a variable of the code). A variable's parameter has the variable's
  type, and is marked as one that can have no value unless the parser knows that the variable has one; the others have
  the type `auto` (a thread-local variable's value is its value in the starting thread).
- The starting code evaluates the values with its own lowering: a variable stays an ordinary frame local of it (never made
  closure-bound by the background expression), a closure is created there, so its object-scope capture is checked then,
  and a captured or referenced variable is shared.
- As no lowering path of the helper, fused or not, can name a variable of the starting code, no function called in the
  new thread sees a value of a top-level local variable: every function can name such a variable, and each thread has
  its own, without a value until the thread assigns it.
- `self` (the signature's `selfid`) is its own parameter: it is always the same object, and the code compiled for it
  differs from the code for another object.
- A reference (`\lvalue`) is held by a parameter of the reference's type; the helper uses a reference to that parameter (a
  `ParseReferenceNode` over a `VarRefNode` to it, made thread-safe as the parser makes a referenced local), which refers
  to the same lvalue, as a reference to a reference parameter does. The parameter is closure-bound, so a reference that
  the called code keeps outlives the helper's frame.
- An implicit argument of an operator in the expression that binds its own is not such a value: the copy counts the
  operands that such an operator evaluates (`copy_value_and_resolve_lvar_refs_bound_implicit()`), and keeps the implicit
  arguments in them.

The helper's parameters are `self`, if the expression uses it, followed by the synthetic ones in the order in which the
values are evaluated. A background expression declares no local variables of its own. An
instruction that evaluates an AST expression with its node (`new hash<K, V>()`, `new list<T>()`, ...) reads a local of
that expression from the thread's local variable stack, so the slot walk (`collectLocalSlotsFromExpr()`,
`lib/QoreIRVerifier.cpp`) must give every such local a slot: a local it misses is not a parameter, and the new thread
raises `LVALUE-ERROR` when it evaluates the expression. The walk has no fallback for a node it does not know, so every
operator class must derive from one of the operator classes it handles (the binary, single-expression and N-operand
bases, `QoreDotEvalOperatorNode`, `QoreExtractOperatorNode`, `QoreSpliceOperatorNode`): an operator that matches none
fails an assertion in a debug build, and `examples/test/ir/IRSlotWalkOperatorCoverage.qtest` reads the headers and
fails for an operator class that does not derive from a handled one.

The copies of calls (`ScopedObjectCallNode` included) release their arguments in `~AbstractFunctionCallNode()`, with
an exception sink of its own; the copies of the other nodes (lists, hashes, operators, the `NewHashDeclNode` and
`NewComplex*Node` classes, `ParseObjectMethodReferenceNode`) release their operands in `derefImpl()`, with the
releasing thread's exception sink.

If the expression calls a method of the starting code's object (`SelfFunctionCallNode` with a non-static or
unresolved method, see `lowerSelfCall()`), `helper_uses_self` is set: the new thread runs with that object as its
context object and holds it with a real reference for the thread's duration, as a background call of the method
does.

A background expression nested in a helper is lowered by the helper's lowering: its values are taken from the
helper's frame, so the outer thread's start captures them, and its use of the object makes the outer helper use it.

### The decomposed calls

A call whose target and arguments are all values that the expression takes when the thread starts - immediate
values, local variables (not reference-typed), thread-local variables, references and implicit arguments
(`qore_ir_is_background_start_value()`) - keeps
the decomposed form: the starting code evaluates them, which is the same, and the runtime builds the call node with
the values (`runDecomposedBackground()`, `qore_rt_background_*()`). Every other expression is lowered to a helper;
there is no AST fallback.

## Runtime

`do_op_background_helper()` (`lib/thread.cpp`) starts the thread: it captures the sandbox, applies the closure
capture rules to each value (`background_check_value_capture()`, with a `BackgroundClosureCaptureHelper`, as
`copy_value_and_resolve_lvar_refs()` does), and gives `BGThreadParams` a `BGThreadHelper` holding the code, the
parameters and a reference to each value. The new thread instantiates the parameters, runs the helper with
`qore_run_background_helper()` (`lib/JITRuntime.cpp`) and uninstantiates them in reverse order, however the helper
returns. If the thread cannot be started, the values are released.

The new thread's call stack is that of AST execution: `*thread start*` followed by the code the expression calls; the
helper pushes no frame of its own.

`qore_run_background_helper()` runs, in that order of preference:

- the AOT helper (`QoreBackgroundHelperCode::aot_fn`) with the starting function's AOT context;
- the JIT helper (`jit_fn`);
- the helper's IR with the IR interpreter, when the starting code runs on the IR tier.

Native code reports an exception by unwinding to this boundary (`QoreJITException`), with the exception already in
the sink, as `UserVariantBase::evalTiered()` handles it. A helper is compiled without speculative guards, so it never
requests a deoptimization; there is no other tier to run it on, and a request is reported as an internal error.

## Native code

`QoreIRToLLVM::emitBackgroundHelper()` lowers the helper with a nested lowering into the same LLVM module, as a
function named `<function>_bg_<n>` (deterministic: `n` counts the helpers of the function), and emits a call of
`qore_rt_background_helper()` (JIT: the instruction and the helper's function pointer) or
`qore_rt_background_helper_aot()` (AOT: the context, the helper's function pointer and the parameters' local slots,
a private constant array). The nested lowering takes the parent's settings (AOT slot map, debug info, batch callees,
exception checking).

In AOT the helper shares the starting function's `QoreAOTContext`, which holds only per-function metadata (slot
tables, expression slots, locations) and is shared by every thread running the function anyway; the values are on the
new thread's local variable stack. Therefore:

- `buildAOTSlotMap()` (`lib/QoreAOT.cpp`) walks the helper at its instruction, without seeding the helper's own IR
  slot ids (`seed_ir_local_slots = false`), so its synthetic parameters and its expressions get slots of the starting
  function in a deterministic order, and a metadata-only compile (`qcc -m --from-objects`) assigns the same slots
  without lowering it;
- the helper keeps the runtime location as the starting function does, storing the addresses of the constant locations
  of the image (`QoreIRToLLVM::getAotLocationConstant()`), so it needs nothing from the context for its locations.

## Serialization

Since AOT binary format version 20 (`QORE_AOT_BACKGROUND_HELPER_VERSION`), a serialized background instruction of the
helper kind (`writeBackground()` / `readBackground()`, `lib/QoreAOTInstRegistry.cpp`) carries whether it uses the
object, each parameter's slot in the helper, and the helper's IR. The helper's locals are all variables of the
enclosing AOT context, so their slot records bind to them (`AOTIRLocalBinding::ENCLOSING_SLOT`), as the locals of a
nested `on_block_exit` handler do. This is what debug IR and the lazily materialized IR of compiled functions use.

## Parse restrictions

A background expression may not modify a local variable of the starting code, nor directly assign or modify a member
of its object (`checkLValue()` in `include/qore/intern/QoreOperatorNode.h`, and list assignment): the expression takes
their values when the thread starts. A local variable may not be passed by reference anywhere in the expression.

## The AST copy of a per-element operand

A call in an operand that an operator of the expression evaluates for each element is evaluated more than once in
the new thread. Such a copy is marked reusable (`AbstractFunctionCallNode::setReusableTmpArgs()`, by
`crlr_call_copy_done()`): evaluating a temporary argument list consumes it (`QoreListNodeEvalOptionalRefHolder`
swaps its values out), so each evaluation uses a copy of the list (`getEvalTmpArgs()`), and a reusable
`SetSelfFunctionCallNode` keeps its object until it is released.

## Regression coverage

- `examples/test/qore/operators/background-thread-eval/background-thread-eval.qtest`: in each execution mode and from
  a compiled module, the arguments, the call target and the object expression are evaluated in the new thread; a
  blocking argument does not block the starting code; locals, members and implicit arguments are taken when the
  thread starts, bound implicit arguments are the operators'; non-call expressions; self calls in a map; exceptions
  of an argument and of the target are exceptions of the new thread (call stack checked); with `--ir-dump`, a local
  used in a hot loop and a background call stays `store.local` and `add.assign.local.int`, the helper evaluates the
  argument expression, and a closure capturing the local is the control (`store.closure`).
- `examples/test/qore/operators/background-top-level-locals/background-top-level-locals.qtest`: 145 expressions, each
  started from the top-level code and from a function, print the same in each execution mode and in a compiled program as
  with the AST interpreter; no function called in the new thread sees a top-level local that the thread did not
  assign, a captured or referenced one is shared, and a variable without a value has none in the new thread.
- `examples/test/qore/operators/background-evaluation-order/background-evaluation-order.qtest`: a value that a find
  expression or an index in a reference changes is the one before or after the change, as the order of the expression
  says, for members, local variables of a function, top-level local variables, thread-local variables and implicit
  arguments, in each execution mode and in a compiled
  program.
- The existing background tests in `examples/test/qore/{operators,threads,classes,closures}` and
  `examples/test/ir/BackgroundOperator.qtest` in each execution mode.
