# Qore JIT and AOT Current Design

## Status

Qore has one LLVM-backed compilation pipeline shared by JIT and AOT:

```text
Qore AST -> Qore IR -> LLVM IR -> native code
```

Runtime modes:

- `--exec-mode=ast`: AST interpreter and default execution mode.
- `--exec-mode=ir`: eager IR lowering and IR interpreter execution.
- `--exec-mode=jit`: eager IR lowering; the program's own functions are compiled
  to native code on a background thread behind a parse-commit barrier, while
  functions imported from modules promote to native adaptively on first use (a
  source module's code is lowered on its first call; see "Tiered Execution").
- `--exec-mode=tiered`: explicit adaptive execution, promoting hot functions
  AST -> IR -> JIT.
- `qcc`: ahead-of-time compiler and artifact inspection tool for executables,
  `.qmod`, `.qo`, and `.qoa` artifacts.

This document is the durable index for the current IR/JIT/AOT architecture. It
should describe stable contracts and link to narrower design notes; transient
milestones and unfinished task lists belong under `docs/plans/`.

## JIT Runtime

JIT-compiled functions call C ABI helpers in `JITRuntime.cpp` for operations
that need Qore runtime semantics: calls, object/member access, exceptions,
closures, local writes, lvalue mutation, context handling, and cleanup.

The JIT path must preserve:

- `ExceptionSink` semantics through native exception unwinding.
- Qore reference ownership for every returned value.
- Local and closure variable coherence when runtime helpers can observe or
  mutate variables outside native SSA state.
- Debugger-driven AST override in tiered mode.

Implicit `copy()` calls are constructor operations, not ordinary methods. Both
parser paths that create `SelfFunctionCallNode` mark that identity before IR
lowering, including the bare-function rewrite that calls `parseInitCall()`
directly. The flag survives argument-list cloning and directs execution through
`execCopy()`, preserving the dynamic class, copy hooks, and exception cleanup.
Normal method dispatch cannot invoke a copy variant: its calling convention is
different. `ImplicitCopyDispatch.qtest` exercises polymorphic copies and failing
copy hooks in all four execution modes.

### Callee access context

A call of user code runs a plain function's body without an object or a class, and a
static method's body without an object in the class of its variant
(`UserVariantBase::eval()`); a closure runs in the context it was created in (a closure
made outside a class has no class context). So a private method reached through an
object, a private member, or a private inheritance of the caller's class is not visible
in a plain function, and a static method sees its own class's, also when the check of
its return value accepts its object as a privately inherited class. Every path that
runs such a body without that call does the same: the runtime fast-call helpers
(`qore_rt_call_fast()`, `qore_rt_call_fast_with_target()`, `qore_rt_call_direct_aot()`,
`qore_rt_call_static_method_direct()`, `execClosureDirect()`) and the IR interpreter's
inline calls of functions, static methods and closures bind the parameters in the
caller's context, then run the body and check its return value in the callee's, in one
scope of `CalleeContextHelper` (`qore_thread_intern.h`).

The helper keeps the thread's context and its `RuntimeConfig` in step, as
`ObjectSubstitutionHelper` does, but updates the `RuntimeConfig` through the thread's
data (`ThreadData::rc`) instead of looking it up, and it does nothing when the thread
has the callee's context already, as for a plain function called from a plain function
or from top-level code. The runtime helpers set the call's implicit arguments with it
(replacing `ArgvContextHelper`, in the same lookup of the thread's data, which the
destructor reuses), and the IR interpreter gives it the thread's data it holds
(`RuntimeLocationCache::thread_data`), so a call that needs no switch costs a few loads
and compares and no lookup of its own. Native code calling a plain function's fast
entry directly (a JIT batch callee, an AOT batch fast entry) switches to that context
inside the frame of the call (`qore_rt_push_native_function_context_v1()`, with the
thread's data that the caller got when it was entered) when the caller can run with an
object or a class (`QoreIRToLLVM::nativeCallNeedsFunctionContext()`: methods, closures
and top-level code) and the callee's body can observe it: a body that the analysis of
context-independent fast entries proves free of it, including the check of its return value, which must
return only scalars and strings (`QoreTypeInfo::returnsOnlyScalars()`, `qore_aot_fast_entry_is_context_independent()`;
`BatchCalleeInfo::context_independent_fast_entry` in AOT code, `context_free_body` in a
JIT batch, `qore_ir_resolve_context_free_fast_entries()`; disabled with
`QORE_DISABLE_JIT_CONTEXT_FREE_CALLS`) needs no switch, nor does a plain function called
from another. The class context of the caller that AST frames record for reflection
(`ThreadData::caller_class`) is not set on these paths.

Code runs with the parse options of its own source, which the runtime sets for each call
that it makes (`enter_compiled_body_options()`).  A direct native call does not set them, in
JIT and in AOT code, and neither does code of a callee that is compiled into its caller.
So both need the same question, `qore_ir_call_keeps_parse_options()`: the options of the
calling and of the called body are known and are the same, all of them, as a program can
read each one.  `QoreIRToLLVM::findBatchCallee()` asks it for every direct call and every
use of the facts of a callee, and `qore_aot_find_nested_callee()` for the facts about a
function that rely on its own direct calls, such as that its entry needs no context: a
call that is made through the runtime after all would make such a fact wrong.  The options
of a body are those of its block (`UserVariantBase::getUniformParseOptions()`), recorded in
an AOT image with the function or closure, never those of its Program, which each parse can
change.  They are not known if a parse directive changes them inside the body
(`StatementBlock::parse_options_vary`).  The native entry of a call through a reference
compares the options of the body with those in effect
(`qore_rt_try_call_jit_callref_entry_t()`), as does a closure that the IR interpreter runs
inline (`runtime_parse_options_match()`).  The entry of a function of another module sets
them, and the entries that run only operations on numbers need none (native leaves, the
call-reference entries of AOT code).

A body whose statements have different options sets them itself: the lowering emits
`SetCodeParseOptions` before each of its statements, and where a statement goes on with its
own expressions after a block of it, as at the condition of a loop
(`QoreIRLowering::emitCodeParseOptions()`); other bodies have no such instruction.  In a
function it sets the options of the thread, and keeps the restrictions that a module
compiled ahead of time inherited when it was loaded (`set_function_parse_options()`); the
runtime's call restores the options of the calling code.  A function whose options change
inside it is therefore never called directly, by itself neither.

A JIT batch also takes the user static methods of its Program as callees (qore#5697).
`collectBatchCallees()` collects the target of a `CallStaticDirect` (the instruction or
an `Invoke` of it) whose method is static, of a class without type arguments, with a
fast entry (approach B eligible: `isApproachBEligible()`), and the call is a direct call
of that fast entry (`QoreIRToLLVM::jitStaticMethodFastEntry()`) only if its arguments
need no binding (`qore_ir_fast_entry_args_need_no_binding()`, as for a function, not
widened: the widening of a narrowed container, the real reference of an object and the
conversions of the arguments are made by the runtime call) and none needs a check for
NOTHING.  A static method runs in the context of its class: the call switches to it
(`qore_rt_push_native_static_method_context_v1()`, `CalleeContextHelper(thread_data,
cls)`, undone by `qore_rt_pop_native_function_context_v1()`) unless the body is
context-free (`context_free_body`).  Every other call of a static method goes through
`qore_rt_call_static_method_direct()`, which builds the whole call context for each call;
with library debugging `dbg_get_static_method_runtime_call_count()` counts those calls
in the current thread.  `JitStaticMethodFastEntry.qtest` checks that the calls whose
arguments need no binding make none, `JitStaticMethodFastEntryBinding.qtest` that each
call that needs binding makes one and that the results, the call stack, the context of
the class, other threads, a sandboxed Program and the thread entry handler of a Program
are those of the AST interpreter in every execution mode and in AOT code.  The call is
disabled with `QORE_DISABLE_JIT_STATIC_METHOD_FAST_ENTRY`.

A call of a method of an object (`obj.m(args)`, as a `DotEvalMethodDirect` or an
`InvokeDotEvalMethodDirect` inside a try block) also takes the fast entry of the method
(qore#8154), when the receiver is an object of exactly the class of the call at run
time.  `collectBatchCallees()` collects the method (not static, not `copy`, the class of
the call is the class of the method, no explicit type arguments) under the same rules as
a static method and one more: the body must not need its normal method frame, as for the
AOT implicit-self fast entry (`isInstanceMethodFastEntryIrEligible()`: no explicit read of
`self` as a local, no opaque AST local access, `self` not AST visible).
`QoreIRToLLVM::jitMethodFastEntry()` lets the call take the entry only if its arguments
need no binding and none needs a check for NOTHING, as for a static method.  The receiver
is checked at run time: `qore_rt_try_enter_native_method_jit_v1()` returns 1 and enters
the object and class context of the method (`QoreNativeMethodContext`, in storage of the
caller, undone by `qore_rt_leave_native_method_v1()`) only for an object of exactly the
class, not being deleted, of the same Program, not sandboxed, with no thread entry
handler to run, no debugger and a receiver of a type that is not parameterized, reading
the status of the object once as the runtime call paths do
(`qore_object_private::checkFastCallEntry()`: the caller holds a reference to the object
for the call, and a delete from another thread does not wait for the method).  A refusal
(0) leaves nothing changed and the call is made through the runtime helper
(`qore_rt_dot_eval_method_direct()`), which dispatches by the class of the object and
raises as the AST interpreter does; the two results are merged with a phi.  With library
debugging `dbg_get_method_runtime_call_count()` counts the calls made through the helper
and `dbg_get_method_fast_entry_count()` the entries made in the current thread.  A
recursion through such calls reaches a greater depth than through the helper before
`STACK-LIMIT-EXCEEDED`, as for functions and static methods, and ends with the same
error in every execution mode.  Not covered: arguments of a type known only at run time,
as the `$1` of a `map` (qore#8169).  `JitMethodFastEntry.qtest` checks that the calls take the
entry, `JitMethodFastEntrySemantics.qtest` the results, errors, call stacks and the
entries taken or refused for each shape (override, subclass, abstract method, deleted
receiver, narrowed container, synchronized, self, closures, copy, generic class,
recursion), and `JitMethodFastEntryLifetime.qtest` that dropping the last reference or
deleting the object while the method runs gives the same outcome in every execution mode
and in AOT code.  The call is disabled with `QORE_DISABLE_JIT_METHOD_FAST_ENTRY`.

A call of a method of the object that the calling method runs on (`m()` or `self.m()` in a
method of the same object) whose target cannot be overridden (a method of a final class or
a final method: a `CallMethodDirect` or an `InvokeMethodDirect`, which the lowering emits
only for such a target, after its self call target check) takes the fast entry of the
method in the same way (qore#8168).  `collectBatchCallees()` collects the target under the
rules above, and the method may be one of a base class of the class of the call (the class
of the call is the class that the lookup starts in); `jitMethodFastEntry()` takes the index
of the first argument (0: there is no receiver operand).  The entry is
`qore_rt_try_enter_native_method_self_jit_v1()`: it enters the *current object*
(`runtime_get_stack_object()`, as `qore_rt_call_method_fast()` takes it) with the checks of
the entry above except the exact class (the target is final, so an object of any class is
called), in the class scope of the variant called (`QoreNativeMethodContext`: a final method
of a base class that reads its private members runs in the scope of the base class, also
when a method of a derived class calls it); any refusal takes the runtime helper
(`qore_rt_call_method_fast()`), which raises as the AST interpreter does.  A call of a
method of a class that is not final and has no final method (`CallMethod`, a virtual call)
and a recursion into the method that is being compiled as the root of the batch still go
through the helper; within a batch a recursive method calls itself through its fast entry as
a function does.  Both entries share one check, forced inline
(`qore_rt_try_enter_native_method_object_jit()`): as its own function it made each call of
the first entry 42 instructions dearer.  With library debugging
`dbg_get_self_method_runtime_call_count()` counts the calls made through the helper.
`JitSelfMethodFastEntry.qtest` checks that the calls make none,
`JitSelfMethodFastEntrySemantics.qtest` the results, errors, call stacks and the entries
taken or refused (a base method that reads a private member, narrowed containers,
synchronized, self, closures, a call after the object deleted itself, a recursion and its
runaway), and `JitSelfMethodFastEntryLifetime.qtest` the outcome of dropping the last
reference or deleting the object while the called method runs, in every execution mode and
in AOT code.  The call is disabled with `QORE_DISABLE_JIT_METHOD_FAST_ENTRY` as well.

`JITStaticMethodDirectCalls.qtest`, `AOTPlainFunctionClassContext.qtest` and
`PlainFunctionCallerContexts.qtest` (constructors, destructors, copy methods, closures,
map and select, background expressions and modules compiled with
`qcc --compile-module` as callers; static methods called from top-level code and
closures; closures made outside a class called from methods) compare this with the AST
interpreter in every execution mode, on the IR tier and in AOT code.

### Calls through function references

Compiled code and the IR interpreter call a call reference or closure value through
`qore_rt_call_closure_0()`, `qore_rt_call_closure_1()` and `qore_rt_call_closure_fast_impl()`
(`JITRuntime.cpp`). A closure takes `execClosureDirect()`; a reference to a user function
whose class is exactly `FunctionCallReferenceNode` or `LocalFunctionCallReferenceNode`
(`qore_get_exact_function_call_reference()`: never a subclass, so a sandbox-bound
reference keeps its own dispatch) takes `qore_rt_try_call_function_reference_t()`
(qore#5578), which has `qore_rt_call_fast()` make the call, with the reference's Program as
the explicit Program, as the generic call has it: no argument list, no
`ResolvedCallReferenceNode::invoke()` or `dispatchValue()`, no variant search or argument
processing (`CodeEvaluationHelper`). It does so only if all of these hold, and otherwise
does nothing and leaves the call to the generic path:

- the facts that the reference keeps (`LocalFunctionCallReferenceNode::FastCallInfo`,
  taken by the first such call, published with a release store of its state and read
  after an acquire load, as threads share a reference) allow it: no explicit type
  arguments, a single variant, a user variant for which
  `UserVariantBase::isStaticallyFastCallEligible()` holds (no default arguments, no type
  parameters, no declared functional domain, not synchronized); every call checks that the
  function still has that single variant;
- the variant has native code or IR, and the call gives an argument for each parameter,
  which it accepts as it is (`closureDirectArgsNeedNoBinding()`, as for a closure: an
  argument of exactly the parameter's type; an `auto` parameter takes the generic path);
- the reference's Program, the explicit Program of its generic call, is the caller's
  current Program or the function's own Program (a reference that another Program made
  to its own function, or one taken with `Program::getCallReference()`, qore#8342), so
  that the call needs no call Program, and its creator context is the current one
  (`ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()`: the same effective parse
  options as the creator recorded, the same kind of Program, and no sandbox provenance or
  origin restrictions recorded for the reference), so that the generic path would apply
  nothing of the creator (`QoreCallReferenceCallHelper`, `QoreSandboxProvenanceHelper`);
  the thread's call Program context is that Program or none, with no call on behalf of
  another Program pending (`runtime_call_context_is_plain()`). A reference made by
  sandboxed code, one called by code other than its creator's Program's (a Program lent
  to sandboxed code, a module calling the script's reference), and one that is bound to
  the sandbox therefore take the generic path. A fix of the generic path that applies
  more of the creator's or the calling code's context (qore#7678, qore#7302) must extend
  `creatorContextIsCurrent()`;
- the function runs in the caller's Program or in a module's Program (module lifetime,
  known once a call from another Program has taken a reference to it): every check, some
  of which read the variant's signature, is made before any Program is entered and
  without a reference to it, as entering one runs its thread entry handlers and charges a
  sandbox's budgets, and only there can the signature not be freed meanwhile
  (qore#5822); a module's Program is held for the call (`QoreFunctionReferenceCall::pin`,
  `QoreNativeCallProgramPin`) before anything of the variant's code is read (qore#8241).
  The function may also run in the reference's Program when that is not the caller's
  and not a module's (qore#8342): the reference keeps the Program allocated
  (`FunctionCallReferenceNode::pgm`), and the admission holds it the same way, which
  counts the thread in it without switching to it (no entry handler, no budget), so that
  the checks cannot see its data freed and its deletion waits for the call; a Program
  whose deletion has started refuses the hold, a miss that leaves no trace, and the
  generic path refuses the call. That call is made by `qore_rt_call_fast_held()`, which
  enters the Program as the generic path does (its context, entry handler, sandbox
  budgets and isolation refusals; a parse or commit in progress refuses it) without a
  count of its own (`ProgramThreadCountContextHelper::setHeld()`, qore#8250), and makes
  the reference's Program the call Program context of the call, as the generic path
  does (`QoreFunction::evalFunction()`: `ProgramCallContextHelper`), so that the frame of
  the call records it. A function of another Program that the caller's Program imported
  takes the generic path, as nothing keeps that Program allocated, and so does a
  module's reference to its own function;
- the callee's Program is not being deleted (`UserVariantBase::pgm_deleted`) and has no
  debugger attached (`qore_rt_debugger_attached()`, as `qore_rt_call_fast()` tests it).

The refusals of a call made by the expression of the background operator (qore#7087)
are those of the generic path: of a reference created by code that may not control
threads (`checkBackgroundCreator()`) and of the code of a Program that may not
(`qore_check_background_direct_entry()`). The frame, the exceptions, the module
Program's entry (which refuses a Program whose teardown has started) and call Program
context (qore#7394) and the callee's promotion are those of a direct fast call
(`qore_rt_call_fast()`). `QORE_DISABLE_FUNCTION_REFERENCE_FAST_CALLS` disables it
(testing only); debug builds count its calls (`dbg_function_reference_fast_calls()`).
`function-reference-fast-path.qtest` compares the results, exceptions and call stacks
with the AST interpreter in every execution mode, on the IR tier and in AOT code, and
checks which cases take it.

The IR interpreter makes the call through a reference (`CallClosureDirect` with a
function reference, unless the call gives its temporaries to the callee) through
`qore_rt_try_call_function_reference_ir()`: the stack check of
`qore_rt_call_closure_fast()`, then the fast call above with its admission unchanged
(an `IR_INLINE` instantiation of `qore_rt_try_call_function_reference_t()`); a call that
it declines takes the generic path at once, without the checks again (qore#9524). An
admitted call of a function of the caller's Program that has IR and no native code is
not made there: the interpreter runs it as it runs a direct call of the function
(`executeInterpreterInlineIRFunctionRef()`: the callee's native leaf or its IR
inline, as `irCallDirect()`), with a per-thread descriptor of the call that stands for
the `CallDirect` instruction (`QoreIRFunctionRefInlineCache`: 4 entries keyed by the
variant's serial, which is never reused, and the argument count; an entry that a running
call uses is never replaced, as the call reads it again when the callee's body returns;
entries are replaced as in the clock algorithm, and a call that finds every entry marked
or in use is made without one), and through `qore_rt_call_fast()` if the callee cannot
run so. The state of a descriptor (the inline call state with the context switch that
`qore_ir_body_is_context_free()` decides, and the native leaf state) depends only on the
variant, its IR and the argument count, not on the caller: the first descriptor that
derives a state with which the call can be inlined publishes a copy of it with the
callee's IR (`QoreIRRefCallTemplate` in `QoreIRFunction::interpreter_ref_call_template`,
set once with a compare-and-swap; a thread that loses the race frees its copy, and the
template is immutable and freed with the IR), and a descriptor filled later for the
variant, in any thread, copies it (`copyInterpreterRefCallTemplate()`) instead of
deriving it again. Calls through references to more functions in turn than there are
entries therefore still fill a descriptor for most calls, but each fill after the
callee's first is a copy (a template published while the native-leaf analysis was
skipped holds no leaf state, so a copy of it repeats that analysis only).
`QORE_DISABLE_IR_FUNCREF_INLINE` disables the inline step (testing only), which leaves
the calls to `qore_rt_call_closure_*()`; debug builds count the inline calls with the
fast calls, their parameters bound in the callee's slots
(`dbg_ir_direct_param_calls()`), the descriptors filled
(`dbg_ir_funcref_descriptor_fills()`) and the fills that derived their state from the
callee's IR rather than copying it (`dbg_ir_funcref_descriptor_derivations()`).
`IRFunctionReferenceInlineCall.qtest` compares the results, exceptions, call stacks,
recursion, threads, the class context of a function called through a reference from a
method and the refused cases with the AST interpreter in every execution mode and with
each switch, and checks which calls run inline and that refilled descriptors copy the
template.

The runtime's fast calls of a user function (`qore_rt_call_fast()`,
`qore_rt_call_fast_with_target()` and the call through a function reference) keep the
function on the stack through the check of its return value and make the check before
they release its parameters, also for a call that gives the references of its arguments
(`qore_rt_check_function_return_value()`), as the AST interpreter checks the value in the
return statement (`fast-call-return-check.qtest`).

#### Call-reference entries of AOT functions

AOT code calls a call reference whose target is not known at the call (a reference given as a parameter or kept in a
local, `CallClosureDirect` and its invoke form) through the *call-reference entry* of the function first (qore#5578).
qcc emits one for each plain function (not a method or a closure) with a single variant whose native fast entry is
context-independent, takes its parameters in their native or NaN-boxed kinds without taking any argument over, and has
no reference parameter (`qore_aot_callref_entry_eligible()` in `QoreAOT.cpp`): an adapter
`<fast entry>_cref(const uint64_t* raw_args, QoreAOTContext* callee_ctx, ExceptionSink*)`
(`QoreAOTCallRefFn`) that calls the fast entry with the raw arguments in the parameters' kinds (the bits of an int, a
float or a bool, or a borrowed NaN-boxed value) and returns its value in the same raw form; the fast entry, which
checks the stack for its frame, is never inlined into it.  Each image (executable, script object or module) emits a
table of `QoreAOTCallRefEntry` records (standard entry, adapter, signature code `ret | kind_i << (2 + 2i)`, parameter
count and kinds) that a constructor function of the image registers when it is loaded
(`qore_aot_register_callref_entries_v2()`) and a destructor function unregisters when it is unloaded
(`qore_aot_unregister_callref_entries_v2()`), keyed by the standard entry (`QoreAOTRuntime.cpp`); both reference the
runtime functions weakly and call them only if present, so that an image loaded by an older library reaches its AOT
runtime identity check.  As the constructor runs before that check, a layout of the records has registration functions
of its own: the images of qcc of qore#5578 A1b give their records of 40 bytes (without the captured values of
closures) to the `_v1` functions, which the library keeps as functions that do nothing, so that the table of such an
image, which Qore then refuses, is never read as 48-byte records (`AOTCallRefRegistrationAbi.qtest`).
The first call through a reference to the function looks the entry up by the
standard entry that its variant holds and publishes it on the variant (`UserVariantBase::getAOTCallRefEntry()`: once,
with a release store; a lookup that found nothing is made again only after more registrations), so the entry serves
every reference to the function, whoever made it.

The call site calls `qore_rt_call_ref_value_<a>_v1()` (no argument, or one native int, float or bool argument) or
`qore_rt_call_ref_boxed_v1()` (NaN-boxed arguments; a call that gives the cleanup slots of temporaries or can pass
references keeps the generic call path), which return 1 with the NaN-boxed value of the call, or 0 having done nothing,
and then the site makes the generic call (`qore_rt_call_closure_fast()`, with a scalar argument boxed and released in
that branch); the two values are joined.  `qore_rt_call_ref_<r>_<a>_v1()` give a native int, float or bool value
instead.  The helper (`qore_rt_call_ref_t()` in `JITRuntime.cpp`) takes the call only if the checks of the runtime's
fast call through a reference pass (`qore_rt_admit_function_reference()`, shared with it: exact reference class,
cached facts, creator context, plain call Program context, background refusals, `pgm_deleted`, debugger), the function
runs in the caller's Program or in a module's (see below), its variant has the native code of
the image with an entry whose kinds take the arguments (and, for NaN-boxed arguments, the parameters' types take them
as they are), and no thread entry handler of the Program must run first; it then pushes the frame of the call in its
own storage (`QoreAOTNativeCallStackLocation`, named by the function, at the caller's location, recording the caller's
Program), calls the adapter with the AOT context of the variant (taken for each call: the variants of module code
loaded into another Program have contexts of their own), and pops the frame.  The debugger check is made in the helper
on every call, in every compilation mode.  `QORE_DISABLE_AOT_CALLREF_ENTRIES` disables the helpers,
`QORE_DISABLE_AOT_CALLREF_ENTRY_EMISSION` and `QORE_DISABLE_AOT_CALLREF_ENTRY_CALLS` the entries and their calls in
generated code (testing only); debug builds count the calls (`dbg_function_reference_native_calls()`).
`callref-native-entry.qtest` compares the results with the AST interpreter.

#### Call-reference entries of AOT closures and calls across Programs

The same call sites and helpers call AOT closures through call-reference entries (qore#5578 A2).  qcc emits one for
each closure created outside a method (no class type) whose body has a context-independent native fast entry
`<closure>_direct_fast(params..., captures..., ctx, xsink)` (the entry that call sites in the closure's own creating
function use), with no varargs, no default arguments and no reference parameter, also when no call site of the owner
calls the closure directly; a closure that captures variables qualifies only if they are read-only variables of the
exact types int, float or bool (`qore_ir_get_readonly_scalar_closure_captures()`) and its body makes no call and has
no loop (`qore_aot_closure_body_admits_entry_captures()`: no `CallDirect` or `CallStaticDirect`, the only calls that a
context-independent body can make, and no cycle in its control flow).  The adapter takes the raw arguments, then one native raw value for each captured
variable, in the order of the closure's captured variables; the table record gives their number
(`QoreAOTCallRefEntry::ncaptures`) and their kinds after the parameters' (in the signature code too).  A closure body
that the IR leaf executor could run gets its standard native entry as well, as the entry is registered and found by it;
that decision is made without the batch callees, so that every compilation of a module (the metadata-only one of a split
compilation too) makes it alike.

The helper's closure branch (`qore_rt_call_ref_closure_t()`) replaces `execClosureDirect_t()` for these closures.  It
takes the call only for a closure of exactly `QoreClosureNode` (an object closure keeps its path) without a class or
generic type context, whose variant has the image's native code with an entry for it that takes the arguments and as
many captured values as the closure has, which runs in the Program that defined its code (`QoreClosureNode::getProgram()
== uvb->pgm`; a closure created in another Program than its code's takes the generic path), that Program being the
caller's or a module's (module lifetime), without fast-call blocks (`UserVariantBase::fastCallBlocked()`: its
Program's deletion started, or a closure of its code runs in another Program) and without a debugger, with a plain call Program context,
no sandbox provenance or origin restriction recorded for the closure, no thread entry handler to run and no exception
pending.  It reads each captured value under its variable's lock (`ClosureVarValue::tryReadNativeInt()`,
`tryReadNativeFloat()`, `tryReadNativeBool()`); a variable that holds no value of its type (emptied with `delete`, or
a reference) is a miss before the body starts, and the generic path runs the closure's code.  Reading the values when
the call is made instead of at each use is indistinguishable from the closure's code only because the body runs no
other code and makes a bounded number of reads without waiting for a write (no loop: a loop polling a captured
variable would see another thread's write in the closure's code): nothing it does can write a captured variable or
order the call against another thread, so a write that
another thread or the creator makes is either before the call, and read, or after all of the closure's reads, as it can
be for the closure's code, which takes no lock between its reads.  A body with calls and captured variables has no entry
(a read at its use could not decline once the body has started).  The call then runs without the closure's parameter
instantiation, `CVecInstantiator`, closure environment, class and call Program context (`CalleeProgramContextHelper`),
none of which a context-independent body observes; the frame is pushed as for a function, named `<anonymous closure>`.
Closures are never cached by identity: everything is read from the closure and its variant on every call, and the entry
is published on the variant.  `QORE_DISABLE_AOT_CLOSURE_CALLREF_ENTRIES` disables the closure branch and
`QORE_DISABLE_AOT_CLOSURE_CALLREF_ENTRY_EMISSION` the closures' entries (testing only).

A function or a closure of a module's Program (module lifetime) called from another Program takes its entry too: the
helper (`qore_rt_call_ref_invoke_cross()`) enters the module's Program with the state of a direct cross-module call
(`QoreRtCrossModuleCallState::enter()`, built from the variant and the reference's explicit Program instead of an AOT
call slot): the Program with the thread's count taken before its deletion is checked (qore#5822; a deletion that
started is refused as the call path refuses it), the runtime parse options of its code (`QoreRtUserCallOverrideHelper`),
its call Program context (`QoreFunctionCallProgramContextHelper`, qore#7394) and the caller's Program for the frame of
the call (qore#7101), then pushes the frame and calls the entry.  A callee of another Program without module lifetime
takes the generic path, as the variant's signature could not be read before the Program is entered; for a function of
the reference's Program, that is the runtime's fast call through the reference, which holds the Program (qore#8342).  The admission's
creator-context check of a function reference applies unchanged.  `callref-closure-entry.qtest` compares the results
with the AST interpreter.

### Direct calls without a parse-time variant

Parsing commits no variant for a call of a function whose argument has a type that it does not know: the
implicit argument of map, select, foldl or the hash version of map over an untyped list or an iterator (such as
`xrange()`), or an `auto` local; the call is matched at run time, which takes the function's only variant for
arguments that its parameters accept, binding a value that has the exact type of its parameter as it is.  The IR
lowering gives such a `CallDirect` instruction the function's only variant
(`QoreIRCallDirectInstruction::runtime_variant`, qore#9525) when it is a user variant that takes exactly the
call's positional arguments, none by reference, has no type parameters, that the fast call paths make
(`UserVariantBase::isStaticallyFastCallEligible()`: not synchronized, reading no implicit arguments, declaring no
functional domain, without default arguments), and whose parameters all have plain types (`int`, `float`, `string`,
`bool`, `number`, `date`, `binary`; `qore_ir_runtime_typed_variant()`).  The IR
interpreter makes the call with it, by the paths of a call that parsing resolved (a native leaf, the callee's IR
inline, `qore_rt_call_fast()`), when each argument has the type of its parameter and is not a value of an enum
type, and the function still has that variant alone (`qore_ir_runtime_typed_call_accepted()`); any other call is
matched at run time as before.  The instruction's `variant` stays null, so the JIT and AOT code make the call as
before; the field is not serialized.  A call in a try block (an `Invoke`) and calls of methods and static methods
are not affected.  `QORE_DISABLE_IR_RUNTIME_TYPED_CALLS` disables it (testing only); debug builds count its calls
(`dbg_ir_runtime_typed_calls()`) and the calls evaluated as native leaves (`dbg_ir_native_leaf_calls()`).
`ir/map-direct-call-inline/IRMapDirectCall.qtest` compares the results, exceptions and call stacks with the AST
interpreter in every execution mode and checks which calls take it.

### Binding of parameters at the fast entry

A call that takes the fast entry of compiled code binds no parameter on the thread's local variable stack: the entry
keeps each parameter in a native slot (`QoreIRToLLVM::preCreateLocalAllocas()`).  The call-site test
(`qore_ir_fast_entry_args_need_no_binding()`) admits an argument whose type the parameter does not accept unchecked
only by these rules, each with a kill switch that makes the calls it admits bound again:

- unused container (step 1): a narrower hash or list for a parameter that the callee never reaches; no prologue work;
  `QORE_DISABLE_AOT_UNUSED_PARAM_FAST_ENTRY`
- object (qore#8015, step 2a): an object of a class for a parameter of the type `object`, also across modules; the
  prologue marks the object with a real reference; `QORE_DISABLE_AOT_OBJECT_PARAM_FAST_ENTRY`
- plain container (step 2b): any hash for `hash` and any list for `list`, in the module of the callee; the prologue
  copies a container with a complex type without it, as the binding does (`qore_rt_strip_plain_container_param()`);
  `QORE_DISABLE_AOT_PLAIN_CONTAINER_PARAM_FAST_ENTRY`
- insensitive read (step 2b): any hash for `hash<auto>` and any list for `list<auto>`, in the module of the callee,
  when every use of the parameter is a read that cannot tell the container from a plain one
  (`qore_ir_collect_insensitive_read_params()`); no prologue work;
  `QORE_DISABLE_AOT_INSENSITIVE_READ_PARAM_FAST_ENTRY`

These rules compare the parse-time type of an argument with the type of the parameter, which is meaningful only when
the value is known to have that type.  Before any of them, `qore_ir_fast_entry_arg_must_bind()` therefore refuses an
argument for a parameter with a declared type unless `qore_ir_expr_type_is_proven()` accepts its expression, and the
call binds its arguments, which checks each value against its parameter.  Proven are:

- a scalar literal or a constant, whose value the generated code holds; not a list or hash expression with elements that
  are evaluated
- a local variable declared with a complete type if every store to it checks the value (see below); not a global or
  thread-local variable, a reference, or a variable declared `auto`, `hash<auto>`, `list<auto>` (also with `*`), whose
  parse-time type is narrowed to that of the value assigned last, or with the type parameter of a generic function or
  class
- a sum, difference or product (`+`, `-`, `*`) whose operands are int or float literals or constants, proven local
  variables declared `int` or `float`, or such expressions again (`qore_ir_get_proven_number_type()`), if one operand
  is known to have a value, and for a float result one that is a float: `n - 1` and `2 * n + 1` are proven.  A variable
  has no value before its first assignment and after `delete`, and two operands without a value give no value, so
  `a + b` with two variables is not proven; nor is `1 + f` with a `float` variable, which is an int if `f` has no value;
  `QORE_DISABLE_PROVEN_NUMBER_ARGUMENT`

Every other expression is not proven, also when its value happens to have the type: the result of a call, a member, an
element, an assignment, and any other operator.  The result of a call is not proven even if the function has a declared
return type, as the class of the object, the values of the arguments (which select an overload) and the version of the
module that provides the function decide at run time which code runs.  The same function decides in the JIT and in qcc
(`lib/QoreIRToLLVM.cpp`) and in the stage of qcc that composes calls (`lib/QoreAOT.cpp`), as a call that the second
stage composes must be one that the first one lowered without binding.  That stage also decides with it whether a
function runs without a context of its own (`BatchCalleeInfo::context_independent_fast_entry`): each of its calls must
then be proven, as no check at run time can take the binding path in such a function.

A list or hash literal with elements that are evaluated is not proven either: its value is always a list or a hash, but
the type of the value follows from the elements when the literal is evaluated (a literal of the parse-time type
`list<auto>` gives a `list<int>` if both elements are ints).  The three rules above for containers (unused, plain,
insensitive read) take any container of the parameter's kind, so they admit such a literal all the same
(`qore_ir_fast_entry_arg_is_container_literal()`), if the callee writes no parameter that could take a temporary over
(`qore_ir_fast_entry_refuses_given_args()`).  The parse-time type of the literal is never compared with that of the
parameter, so the call of a function that copies, returns or passes on a `list<auto>` or `hash<auto>` parameter is bound
as well.  The value of such a literal is never NOTHING, so the call needs no check for it
(`QoreIRToLLVM::fastEntryArgumentKnownNotNothing()`): the value facts of a list literal say so, and a hash literal is
known by the instruction that makes it.

Known limit: the guard for an optional int, float or bool parameter and the guarded calls of a call reference ask for a
proven argument themselves: such a call with a list or hash literal is bound, which is correct but not faster (a literal
beside an optional int argument, for example).

An argument that is not proven also takes the fast entry if its value has the type of the parameter:

- a value that the code holds as a native int, float or bool has that type, whatever its expression
  (`QoreIRToLLVM::getLoweredNativeOperandFacts()`); it needs no check
- the type of another value is checked when the call runs, if the parameter is declared `int`, `float`, `bool` or
  `string`, or one of these with `*`, and the parse-time type of the argument is the same type, with or without `*`
  (`qore_ir_value_type_check_flags()`, emitted by `QoreIRToLLVM::emitFastEntryValueTypeCheck()`): a few instructions
  test the tag of the value, and for a string that is a node, the type of the node.  A value that passes is one that
  the binding takes as it is.  Every other value takes the call that binds the arguments, which converts it or raises
  the error of the parameter: no value, a value of another type, an int beyond 48 bits, and a float that is held in a
  node.  All arguments are evaluated before the check, in the same order for both calls.
  `QORE_DISABLE_FAST_ENTRY_ARGUMENT_TYPE_CHECK` makes these calls bound again
- a proven sum, difference or product that the code holds in boxed form, as one operand has no value (`a + 1` before
  the first assignment of `a`), has the same check, which gives the fast entry its native value

An unproven list, hash or object is always bound, as its complete type (that of the elements, or the class) would have
to be compared; so is an argument whose parse-time type is `auto` or a union.  The parse-time type of an expression
that reads through a variable of a reference type, or a variable with a narrowed type, is no fact about the value
(`qore_get_call_arg_value_type()` gives `auto` for it): it only selects the check of an `int`, `float`, `bool` or
`string` parameter, and a value of another type is bound.  Calls that are merged with the use of their result, calls of
closures and code references, and calls of functions with reference parameters have no check.  A local variable with the
declared type keeps a value for the fast entry (`list<int> l = get_list();`).

`qore_ir_classify_local_stores()` decides after the lowering of a function which of its local variables are given only
checked values (`LocalVar::storesChecked()`).  `qore_ir_get_local_store_kind()` lists the instructions whose stores
check the value; every other instruction that writes a local variable makes it unproven, and one whose variable is not
found makes every variable of the function unproven: the variable of a `foreach` statement or a catch block, one that
a closure captures, one that a reference is made to, and a top-level variable.  The search covers the blocks of
`on_exit`, `on_success` and `on_error` handlers and of background expressions, which are functions of their own.  The
parameters of the function of a background expression that hold the values which the starting code took are never
proven: these can be the values of unproven variables, and the new thread does not check the parameters.  An
instruction that evaluates code of the function as AST (`Context`, `Find`, `Summarize`, the generic `DotEval*` calls,
the keys of the reference of a `foreach` loop, and arguments that are not lowered as operands) can store to any variable
there, so it makes all of them unproven too.  A new IR opcode must be classified there (a static assertion fails until
it is).  The generated code of a store leaves the check out only for a value of
`qore_ir_find_checked_values()` (constants, the results of the conversions and operators that compute an int, a float,
a bool or a string, and variables with checked stores) and for native values; the declared return type of a call does
not suffice.  A variable declared `auto`, `hash<auto>` or `list<auto>` is never such a value
(`LocalVar::hasKnownValueType()`, which also decides for the arguments and for the member values of a hashdecl literal
that scalar replacement removes), as its reads have the narrowed type, which a `push` or an assignment of a key does
not keep.

The initializers of hashdecls and typed hashes and the return of a function with a declared return type rely on the type
of such a value only.  A `return` converts every other value by the declared type, whatever instruction gives it, in a
fast entry of the JIT and in qcc code (`QoreIRToLLVM::getKnownValueFacts()` is the same question for the lowered value).
The checks read a NaN-boxed value: an int, float or bool in its native form, which `nanboxed_values` does not record,
has a known type also if the IR has no facts for it, and is boxed before a check or needs none.  Whether a value is
native is never concluded from its facts.  An element that is read from a list in its native form is not known: the read
converts it, but the element itself is stored (`native_boxed_sources`).  A call-site summary of qcc, which takes the
place of a call, is also made for a function that returns a member, an element of a list or hash parameter, a string
made from other values or the result of a direct call: its result is not proven, like that of any call.  A fold
that removes the call of such a function with a list or hash literal removes the check of the parameter with it, so it
is made only if the type of every element is known and is the one that the parameter declares.  In the same way, the
summary of a function contains the body of a function that it calls only if the type of each argument needs no check in
the called function, and a comparison is made in the place of the call that gives one of its sides only if the type of
the other side is known.

The loops over lists of `int`, `float`, `bool` or `string` elements (`TypedForeachNext*`) are generated only for a list
expression, a constant list and a local variable declared with the list type, and check the type of each element that
they take; a loop over any other source assigns each element as an assignment does.

The type of a list or hash must not say more than its values have, as an assignment or the binding of a parameter
compares the types of containers and not their values.  So code that makes a container gives it a value type only from
values that it has checked, or lets the type follow the values, as `qore_rt_list_append_exact_v2()` does for the
values that `select` adds to a `list<string>`.  `qore_rt_list_set_common_type()` and
`qore_rt_list_set_scanned_type()` check and convert the values, as a push does, before they give a list the element
type of a `map` or `select` expression, as
`qore_rt_list_set_scanned_type_from_source()` does with the values of an iterator, whose declared element type proves
nothing.  The elements that `select` takes from a list or a buffer are stored as they are: the result gets their common
type, or else the element type of the source, for which each of them is then checked in the same way (with "or nothing"
for a list of selectors such as `l[0..5, 1]`, as an index outside the list gives no value).  An initializer of a
hashdecl or a typed hash leaves its checks out only for the values that a store does not check.

A read of a hash key or of a hashdecl member leaves the test that its base is a hash out only for such a value too: that
a value is known to be assigned says nothing about its type.  The stores of a variable declared `hash<auto>` prove that
much, so its keys are read without the test; a hashdecl member is not.

`ir/FastEntryArgumentTypes.qtest` compares the results in every mode by the source of the argument, and
`ir/CheckedLocalStores.qtest` by the way in which a variable is given its value.

A call of a capture-less closure that the lowering fuses with its creation (a closure stored in a local and only called
through it; JIT and AOT) takes the closure's native entry (AOT: `_closure_native_dispatch_<n>` and the closure's
`_direct_fast` entry; JIT: the closure's `_fast` entry (`%jit_native_closure_result`)) only if
`qore_ir_native_closure_call_eligible()` and `qore_ir_fast_entry_operands_need_no_binding()` admit its arguments.  The
IR's value facts of an argument read in a loop are often weaker than its value: the local value facts dataflow forgets
what it knows of the locals at a call of an unknown callee, so a local read after one has the facts of its declared type
with its assigned state unknown (`*int`, boxed) even when the lowering holds it as a native `int`.  For these two tests
an argument therefore takes the facts that its lowered representation proves
(`QoreIRToLLVM::getLoweredNativeOperandFacts()`): a native `i64`, `double` or `i1` value that is not NaN-boxed is an
assigned, never NOTHING, reference-free `int`, `float` or `bool`.  A value read natively from a boxed element
(`native_boxed_sources`: `ListGetInt`, `ListGetFloat`) or with a cleanup slot (`invoke_alloca_map`) keeps its IR facts,
as for `emitScalarCallRefEntryCall()`.  The element of a typed list reaches only a closure called where it is created
(in a `select` or `foldl` operator, for example), never a stored closure's call, which has only locals and constants as
arguments, as any other argument pins the call's target (`PinCallTarget`), which ends the fusion.  The native read
converts an element that is NOTHING to a native zero, while `boxValue()` gives the generic call the element itself, so
the exclusion keeps such a call where it binds the element; the language refuses NOTHING as the element of a typed
list (an assignment past its end, `delete`, `remove`, `cast<>()` and an append raise `RUNTIME-TYPE-ERROR`), but the
rule does not depend on it, and must stay as long as a native read can differ from its element.  The exclusion of
boxed sources is kept by design: it is why the `select` calls of the fixture's `element_args()` take the generic path,
which gives the result of the native entry (its `foldl` calls take the generic path for reasons other than this rule).
A value with a cleanup slot that reaches such a call is NaN-boxed.  Before this rule the calls of stored closures took
the generic path
(`qore_rt_call_immediate_closure_aot()` or `qore_rt_call_immediate_closure()`, about 2900 instructions per call against
150 in AOT code, qore#9522); `QORE_DISABLE_LOWERED_NATIVE_OPERAND_FACTS` disables the rule (testing only), and
`examples/test/ir/AOTCapturelessClosureCalls.qtest` checks the paths that AOT and JIT code take.

The JIT call of a fused closure's `_fast` entry is guarded by the check of an attached debugger that the call of a static
method's fast entry makes (`qore_rt_aot_direct_call_mode` below 2, `emitJitDebuggerGuardedStaticCall()`): with a
debugger attached to any Program, the call is made by `qore_rt_call_immediate_closure()` (or its `_consume_args` form),
in the block `jit_closure_debugger_call`, which calls the closure through the call path while a debugger is attached to
the closure's Program (`qore_rt_debugger_attached()`), as the generic call did at each call before the rule.  The fast
entry gives the closure's locals slots of their own, makes no block events and ignores the debugger's requests, so a
frame that was running when a debugger attached would otherwise call it after the attach
(`examples/test/qore/debug/debugger-step-flow/`, the `callpath_closure*_caller` cases, which also cover the conversion
of the result to the return type of the fast entry).  AOT code takes the native closure entries only when it is compiled
without debugging (`aot_debugger_checks`).

The kill switches of the plain container and object rules gate only the call-site test; the prologue of a function whose
parameter has the plain type always makes its conversion (it returns a hash or list that has no complex type as it is,
with no copy and no reference of its own).  A parameter whose argument the caller lends (the borrowed form: the entry
takes no reference and the exit releases none, except for an object, see below) is converted by
`qore_rt_strip_plain_borrowed_param()`, which returns
NOTHING when the argument needs no copy and otherwise the owned copy, which the exit releases like the value of a local;
only that copy makes the parameter take a reference (`qore_aot_fast_entry_param_takes_ref()` does not count a plain
container parameter, whose copy is made only for an argument with a complex type).  The test of an argument that needs
no copy is a few instructions of the helper (about 13 per parameter, measured 2026-12: plain-given calls cost 45 (jit)
and 64 (qcc) instructions more per call than before the binding was done at the entry, which is what the strip costs).

An object that a lent parameter gets is not only lent: the entry takes a reference to it
(`qore_rt_weak_share_borrowed_param()`) and releases it at its exit with the parameters, on every path, as the binding
on the runtime stack does.  The caller can have read the object through a weak reference, which keeps its memory but
not the object, and the code that runs can release the last strong reference.  A list or a hash needs none: a read
through a weak reference gives the caller a strong reference to it, which it keeps until the call returns.

Memory that the copy of a container cannot allocate raises MEMORY-ALLOCATION-ERROR, as the binding on the runtime stack
raises it (`instantiateFastCallParams()`): the conversion helpers (`qore_rt_strip_plain_container_param()`,
`qore_rt_strip_any_param()`) catch the `std::bad_alloc`, leave the parameter holding the argument as given and raise in
the sink, and the first instruction of the function checks the sink once (`entry_bind_check_pending`) and takes the
exit of an exception, which releases every parameter; the body does not run.  The conversions
(`map_get_plain_hash()`, `map_get_plain_list()`) release the argument only once the copy is made, so that a failed copy
leaves the argument with its reference.  The same holds on the runtime stack: `UserVariantBase::setupCall()`,
`instantiateFastCallParams()`, `instantiateInterpreterFastCallParams()` and the direct-parameter binding of the
interpreter catch the `std::bad_alloc` of the conversion, raise MEMORY-ALLOCATION-ERROR and release the argument and the
parameters bound before it, so that a failed copy raises the same exception on every path.  The list of the arguments
beyond the parameters (`argv`) follows the same rule.  `AOTParamBindingAllocFailure.qtest` and
`NativeCallAllocFailure.qtest` check this in every mode.

A call helper that makes a list of its arguments makes it with `qore_rt_new_call_arg_list()`, or with
`qore_rt_try_new_call_arg_list()` if it has bound parameters to release before it raises the exception; both are out of
line, so that a call that needs no list has no handler.  `buildArgListFromNanBoxed()` (calls of methods) and
`bgBuildArgList()` (`background`) make the list in the same way and return no list for a call without arguments as
well, so their callers check the sink before the call, after the owners of the given arguments are released.  A direct
call of a function takes one of the lists that the thread keeps, and has a handler of its own.  A `std::bad_alloc` that
leaves a helper of native code ends the process, as no handler above it can release what the code holds.

An object parameter marks its object with a real reference for the call, as the binding on the runtime stack marks the
object of a variable (`check_lvalue_object_in_out()`, qore#8327), and the exit releases the mark with the value
(`qore_rt_object_slot_release()`).  The parity is partial: the binding on the runtime stack marks the object that any
variable holds, the fast entry only the object of a parameter whose type is `object` (a class-typed parameter keeps the
object alive through the runtime stack of the caller, and a parameter of the type `auto`, or `any`, is not marked: an
object that such a parameter holds as the only reference to it is not marked with a real reference while the function
runs).  This is a known limit of the fast entry, not a difference that a program can observe through the reference
counts the language exposes.

## Tiered Execution

Tiered mode lowers `%modern` script functions and methods to IR when their Program
is committed, while user module code and closures are lowered on their first call
in normal execution (code evaluated during `qcc` compilation keeps
`--jit-ir-threshold`, default 100). Functions are promoted by call count:

- AST -> IR on first call for user module code and closures in `ir`, `jit` and
  `tiered` modes (`UserVariantBase::evalTiered()`, qore#5719, qore#10292), or
  after `--jit-ir-threshold` calls under `qcc`.
- IR -> JIT after `--jit-jit-threshold` calls.

IR lowering recurses with the nesting of the code, so it stops while the thread's
IR lowering stack reserve remains above the thread's stack limit
(`q_thread_ir_lowering_stack_reserve_exceeded()`, also checked by the walks of
the code that lowering and IR optimization make), and the function runs on the
AST tier, which checks the stack itself. The reserve of a thread
(`qore_ir_lowering_stack_reserve()`) is a quarter of the stack that the thread
can use above its stack limit, at most `QORE_IR_LOWERING_STACK_RESERVE`
(128 KB) and at least `QORE_IR_LOWERING_STACK_MIN_RESERVE` (16 KB), set in its
TLS with the parse stack reserve (see design/qore-module-structure.md); with
AddressSanitizer, whose frames are much larger, it is always the largest one.
As with the parse stack reserve, the stack guard below the limit is what keeps
the thread from overflowing its stack; the reserve makes lowering stop before
the stack that it uses between two checks reaches the limit: at most 7 KB
measured (x86_64, release and debug builds, code nested as deeply as the parser
accepts), so walks of the code made while lowering either check the stack
(`qore_ir_walk_stack_reserve_reached()`) or are loops
(`collectAllStatementLocals()`, the string concatenation chain of `lowerPlus()`),
never unchecked recursions.

A lowering stopped for lack of stack (`QoreIRLowering::stackLimitReached()`,
also when a nested lowering of a handler, a background expression or a callee,
or a walk of the code, stopped) is not a failure of the function: its gate
(`QoreIRLoweringGate`, which serializes the lowerings of a variant as
`std::call_once()` did, but stays open until a lowering is final) is opened
again, and the variant records the stack that a new lowering needs: one and a
half times the stack that the stopped one could use above the reserve
(`q_thread_ir_lowering_stack_budget()`, `qore_ir_lowering_retry_budget()`), at
least 16 KB more. A later call with that much stack lowers it again
(`UserVariantBase::lowerIR()`); a call with less returns after a comparison, so
that a function called at every level of a deep recursion is lowered again only
a few times as the recursion returns, not at every level. The trade-off: a
function whose lowering stopped with more than two thirds of the most stack that
any of its calls has (all its calls run in threads of one small size, and the
first one deep in the stack) stays on the AST tier. A lowering that would stop
at its first check stops before it starts (`attemptIRLowering()`). A lowering
that failed for another reason after a walk of the code stopped at the reserve
(and gave its conservative answer) is taken as stopped for lack of stack too,
so it does not raise `IR-COMPILATION-ERROR`; this can only happen near the
reserve. The reserve's minimum was measured on x86_64; on the platforms with a
small stack guard (ppc64, sparc, parisc) it is the same, as the stack used
between two checks does not depend on the guard.

The code lowered at commit (`eagerlyCompileAllFunctions()` in `lib/QoreProgram.cpp`, in the ir, jit and tiered
modes) is the code that the committing Program defined: the variants whose `UserVariantBase::pgm` it is and the
classes it declared (`qore_class_private::declaredBy()`), without the variants that have code compiled ahead of time;
a Program that imports a module never lowers the module's code.  A user module's Program (`PO_IN_MODULE`) lowers
nothing at commit: a function or method of a user module, and a closure in either a script or a module, is lowered on
its first call in the AST tier of `UserVariantBase::evalTiered()` (under `qcc`, module code and closures keep
`--jit-ir-threshold`), so that loading a module from its source or creating uncalled closures lowers only the code that
runs (qore#5719, qore#10292: lowering the whole HttpServer source stack at commit tripled its load time).  The calls
made at the same time as the first one wait for its lowering in the variant's
lowering gate (`QoreIRLoweringGate`, see below) and run the IR that it published;
`QORE_IR_TEST_LAZY_LOWER_PAIR=<name>` makes the lowering of a function wait for a second call, which
`examples/test/ir/module-code-ir-tier.qtest` uses, and
`QORE_IR_TRACE_LAZY_LOWERING` reports each first-call lowering.  The compiler (`qcc`) thus does not lower a module's
code at commit, as before, and the code it generates does not change.  A script's code that cannot be lowered is a
parse error; a module's, and the code parsed in a module's context by a Program that the module creates, runs on the
AST tier and is reported only as an IR fallback (`QORE_IR_TRACE_FALLBACK`), once, so that a module that loads in the
AST interpreter loads in every mode.  An IR call site whose callee is not lowered yet, but can be
(`qore_ir_unlowered_callee_may_be_lowered()`: its lowering has not failed, its Program runs in a mode that lowers code
and its parse options support IR), stays unchecked (`ensureInterpreterInlineIRFunctionState()` for functions,
`ensureInterpreterResolvedInlineIRCallState()` for methods), so that a later call inlines the callee once its first call
has lowered it.  A module function is promoted only by a call that found it on the AST tier, so a call forced to the
AST tier (an attached debugger) never moves native or AOT code to the IR tier, and qcc keeps the normal threshold, so
that module code run while it compiles gets no runtime IR that would change the generated code.

With `QORE_IR_TRACE_AST_TIER` set, every call that tiered execution runs on the
AST tier is reported on stderr, and `QORE_IR_TRACE_FALLBACK` reports every fall
back from IR to AST; `ExecModeHarness::run_ir_tier()` fails a test run that shows
either, so a test of the IR tier cannot pass on the AST interpreter.

Native compilation always runs asynchronously on a background thread; promotion
is non-blocking, so a function keeps executing through the IR interpreter until
its compiled form is ready. Program teardown drains only that Program's own
pending background compiles (matched via `QoreIRFunction::pgm`; a compile with no
owning program is treated as matching any teardown), before it deletes any of its
data (its constants first), so destroying one Program
never serializes behind unrelated Programs' compilation.  It waits for the
compile in progress only while that compile lowers the Program's IR or publishes
its result; a compile in the LLVM phase is detached and its result discarded, so
teardown never waits for LLVM (see "Background JIT compiles" in
design/program-teardown-lifetime.md).

Process shutdown has two ordered JIT phases. It first permanently stops and drains
the background compiler, making its raw references to Program-owned IR safe before
Program teardown begins. Published native code remains mapped while user-module
delete callbacks, registered shutdown handlers, atexit callbacks, and static
destructors can still execute Qore functions. Normal `qore_cleanup()` releases the
LLVM execution engine only after all module Programs have been destroyed. A direct
`exit()` stops compilation but leaves the immortal engine for the operating system to
reclaim, because callback registration order cannot prove that no later process
callback will invoke a published entry point. This boundary prevents both compiler
work from outliving its source IR and cached native function pointers from outliving
their executable mapping, without adding checks to the runtime dispatch path.
Stopping the compiler detaches a compile still in LLVM rather than waiting for it,
and leaves its thread running; `qore_cleanup()` then leaves the engine to the
operating system too, as it cannot be destroyed under an active compile.

Threads that run LLVM are started through `q_start_llvm_compile_thread()` with an
explicit 8MB stack (`QORE_LLVM_COMPILE_STACK_SIZE`), never with `std::thread`, which
cannot request a stack size and takes the platform default: `RLIMIT_STACK` (8MB) on
glibc but a fixed 128KB on musl.  LLVM's analyses recurse over the IR without a depth
bound -- ScalarEvolution recurses once per chained affine add-recurrence -- so a
default-sized musl thread overflows its stack inside LLVM, with no qore frame beneath
the LLVM frames.  Recursion depth follows the number of chained induction variables
rather than function size, so the native-compilation budget is no substitute.  This
applies to the JIT background compile worker and to the AOT codegen thread pools alike.

Failed lowering or compilation disables promotion for that variant rather than
retrying on every call. Debug attach can force dispatch back to AST so debugger
semantics remain predictable; JIT-compiled native code also emits
statement-boundary debug events (gated on `PO_ALLOW_DEBUGGER` and dormant until a
debugger attaches) so an already-running native frame stays debuggable.

### Publication of Shared Tiering Caches

Promotion writes into state that every thread executing the function shares, while
other threads are already running it. Two caches carry that traffic, and both follow
the same contract: one writer publishes with a release store, and no reader touches
the payload without first taking the matching acquire edge. The caches are strictly
optimizations, so a thread that loses a race takes the generic path for that call
rather than blocking.

`UserVariantBase::cached_ir` holds the variant's lowered IR body. It is published
exactly once, by whichever writer wins a CAS from `nullptr`
(`UserVariantBase::setCachedIR()` and `UserVariantBase::attemptIRLowering()` are both
writers, and the `ir_lower_once` flag orders lowerings against each other but gives
no edge to `setCachedIR()`, which publishes without holding it). The winner's body is
never replaced: a published generation is kept alive by `jit_owned_ir` because JIT
code embeds raw pointers into its instructions, so overwriting the pointer would
strand readers on a body nothing owns. A losing writer deletes its own body, which is
safe precisely because that body was never published. Readers go through
`getCachedIR()`, whose acquire load is what orders the pointee's initialization; a
reader that dereferences the result repeatedly hoists it into a local, because the
value cannot change once published.

The interpreter's per-instruction inline call caches (`inline_ir_state` and the
`cached_callee_ir` / `cached_uvb` / `cached_return_type` / `cached_object_class` /
`cached_class_ctx` / `cached_method` payload on the direct-call instructions) are
governed by `QoreIRInlineStateClaim` in `include/qore/intern/QoreIR.h`. A thread may
write the payload only while holding the claim it takes by winning a CAS from
`QORE_IR_INLINE_UNCHECKED` to `QORE_IR_INLINE_CLAIMED`, and may read it only after an
acquire load of the state returns a value greater than zero. A claim holder writes the
payload only immediately before publishing its verdict, so a holder that bails out
early leaves the cache untouched and returns the state to `QORE_IR_INLINE_UNCHECKED`
for a later attempt; the release is itself a CAS from `QORE_IR_INLINE_CLAIMED`, so it
cannot undo a verdict that was published. Because nothing may read the payload at
`QORE_IR_INLINE_UNCHECKED`, IR lowering does not pre-seed it -- the interpreter
resolves the same values from the variant on first execution instead. The claim is
never held across execution of the callee, and a failed claim never blocks, so a call
site that re-enters itself recursively during resolution simply takes the generic
path.

Publication safety does not make the pointees live. A call site in one Program can
call an object of a class from another Program (the ncurses widget gallery calls
`QRepl::joinEvaluation()` on an untyped object whose class lives in a child Program
that each story reset replaces), so a published dot-eval cache can name a class, method
and callee that are freed with their Program, and a later class can be allocated at the
same address (qore#5631). A raw pointer is therefore never a cache key on its own:

- The dot-eval inline cache records `qore_class_private::getInstanceSerial()` of the
  receiver's class and of the class context next to their pointers
  (`cached_object_class_serial`, `cached_class_ctx_serial`) and a hit requires both to
  match the live receiver's class and the running code's class context, which can be
  read safely because they are in use. The serial is process-unique and never reused,
  unlike the class ID (which a class copy keeps) and the address; a `QoreClass` wrapper
  sharing its private class shares the serial, so it is the same class. A matching
  serial proves that the cached class is the live receiver's, so the cached method,
  which belongs to that class or one of its parents, is alive too. A mismatch takes the
  generic path; the published state is never replaced, so the call site stays generic
  after its class is gone, exactly as for any other receiver class.
- The AOT method dispatch cache (`QoreAOTMethodDispatchCache`) keys its entries by class,
  class context and argument type pointers, so `qore_get_method_dispatch_epoch()`, which
  every entry must match, also increments when a class (`~qore_class_private()`) or a
  hashdecl (`~typed_hash_decl_private()`) is destroyed: an entry naming one is stale
  before its memory can be reused. Parameterized and derived types are purged with
  their base class, so they are covered as well. The caller and object Programs are
  keyed by their never-reused `QoreProgram::getProgramId()`, as a Program can be
  destroyed without destroying a class.
- A hit calls the method without a lookup. When the Program of the lookup is not the
  current one (`methodEvalContextIsCurrent()`), the hit makes the entry into it that the
  lookup makes (`getMethodForEval()`'s `QoreProgramLookupEntry`) with
  `qore_class_private::enterMethodEvalContext()` and hands it over to the call
  (qore#8383), so its checks are those of the lookup: trusted-build isolation
  (qore#8174), a deleted Program or class (qore#8207), and a Program whose teardown has
  marked it; a qcc executable enters the Program as often as the interpreter does, also
  for a method that runs in another Program (one that the class inherits from a class of
  another Program) or in none (a builtin method) (qore#8466).
- Private access of sandboxed classes (qore#6843) is decided from the classes'
  `sandbox_ctx`, which is set when they are committed (`initSandboxAccess()`), so the
  class context and the receiver class in the key decide it.
- The inline method cache of an IR call site
  (`tryExecuteInterpreterInlineIRDotEvalMethod()`) also finds the method of a warm call
  site without the lookup, for a receiver of another class than the parse-time one, and
  makes no entry; it keeps the checks of the lookup's entry as follows (qore#8466):
  - Trusted-build isolation (qore#8174): the entry refuses the Program of the class when
    the isolation of the thread's trusted build refuses its sandbox managers, read at the
    time of the call. The cache holds no isolation state, and the object's sandbox
    provenance, which the call applies, is recorded when the object is created and does
    not always name the Program's isolation domain. So the cache is not used while the
    thread runs in a trusted build that sandboxed code called: such a call makes the
    lookup. The thread data is read only while an isolation exists in the process
    (`qore_sandbox_isolations`, the number of live `QoreSandboxIsolation` objects;
    `qore_sandbox_isolation_maybe_active()`), so a hit costs one load of a global
    otherwise.
  - Deleted Program (qore#8207): the hit path leaves the call to the lookup when the
    Program of the object's class no longer holds the class
    (`qore_class_private::runtimeObjectCallOwnerLive()`) or its teardown has marked the
    class (`qore_class_private::source_closed`, set for the classes of the Program before
    the Program is marked), as a method inherited from a class of a live Program runs in
    that Program and its own entry refuses nothing.
  - Not covered: the refusals of the entry into a module Program once the module
    Programs are closed, and of a foreign thread by the teardown at the end of the
    process; both happen only while the process shuts down.
  `dynamic-method-cached-lookup-checks.qtest` checks the isolation and deletion cases on
  warm call sites in every mode and in qcc executables; its Program allows the debugger,
  and the IR interpreter does not inline the methods of such a Program, so
  `dynamic-method-inline-cache-checks.qtest` checks the deletion cases of a method of the
  test's own Program, also while the teardown waits for a thread (with the debug
  teardown hold).
- Its entries are read without a lock. A writer (with the cache's `qore_cache_stripe_lock()`) that
  fills an empty slot adds the entry to `owned_entries`; one that replaces a stale entry
  puts the new entry in the replaced one's place in `owned_entries`, so `owned_entries`
  holds exactly the entries in the slots, and after releasing the lock retires the
  replaced entry to an epoch-based reclamation domain (`QoreEpochReclaimer`,
  `include/qore/intern/QoreEpochReclaimer.h`), which frees it once no reader can hold it.
  A lookup announces its read section in its thread's record, and only the method and
  variant of a matching entry leave it. Before (qore#7459), every replaced entry was kept
  until the process ended: because entries are keyed by Program IDs and any class
  destruction makes them stale, a process that kept creating and destroying Programs grew
  by an entry per call target reached on each cycle.
- The reader records are allocated on the heap, never freed, reused, and published with
  a lock-free push, so a lookup takes no lock. A Qore thread's record is kept in its
  thread data: `qore_get_aot_dispatch_thread_context()` (lib/thread.cpp) gives the
  dispatch its class context, Program, run-time parse options and record from one
  lookup of the thread data, and the record is released when the thread data is deleted.
  With `membarrier(MEMBARRIER_CMD_PRIVATE_EXPEDITED)` available (Linux; the flag that
  the call stack's pops and walks use), a lookup's read section has only a compiler
  barrier and a writer issues the process-wide barrier after its fence, as a call stack
  walk does; elsewhere both sides use seq_cst fences. A failed process-wide barrier ends
  the process, as the readers cannot switch to a fence. A retirement only stamps and
  queues the entry; the fence, the barrier and the scan of the records run once 32
  entries are pending (or on an explicit `reclaim()`), so a burst of replacements after a
  class is destroyed interrupts the other threads once per batch, and at most a batch
  waits while no reader holds it. A thread's record is acquired on its first cacheable
  dispatch, a failed allocation is not retried (its lookups miss), and the record is
  cleared when released, so code that still runs with the thread data never uses a
  record another thread has claimed. A cached by-name dispatch so costs fewer
  instructions than before the change (callgrind, AOT modes: 38 fewer per call). The domain's
  lock is held across `fork()`; the child clears every other thread's announcement,
  releases the records found through the thread-local pointer (threads that are not
  Qore threads) and leaves those of thread data in use, as a thread data deleted in the
  child releases its own. A writer retires after releasing the stripe lock, as the
  domain's lock has a lower rank (see `design/fork-handlers.md`).

`examples/test/ir/InlineMethodCacheClassLifetime.qtest` runs persistent call sites over
destroyed Programs and, with a debug build, the C++ unit tests
(`dbg_run_method_cache_lifetime_tests()`), which model the reused address
deterministically by giving a published entry the serial of an earlier class.
`examples/test/ir/AOTDispatchCacheReclaim.qtest` runs an AOT-compiled call site over
destroyed Programs and checks, with a debug build, that every replaced entry is freed
(`dbg_aot_dispatch_reclaim_stats()`), and that lookups in reader threads stay correct
while a writer replaces and retires the entries (`dbg_aot_dispatch_reclaim_stress()`).

## AOT Compiler

`qcc` is the dedicated AOT compiler. It supports:

- Script executables.
- User modules as `.qmod`.
- Per-file `.qo` object files.
- `.qoa` archives for C/C++ hosts.
- Link mode: `qcc -o binary *.qo`.
- Metadata inspection: `qcc --dump-info`, `--dump-symbols`,
  `--dump-sections`.

AOT metadata uses the QORD binary format. Feature flags protect runtime
compatibility: readers reject artifacts requiring unsupported IR/AOT features.

For the object-file and module artifact contract, see
[`aot-object-files-and-module-artifacts.md`](aot-object-files-and-module-artifacts.md).

For multi-file script/application AOT, see
[`aot-script-context.md`](aot-script-context.md).

### Parallel Backend Codegen (split-after-opt)

`qcc` can parallelize LLVM backend codegen for a single compilation. It optimizes
the whole module once (so cross-function optimization is unaffected), then
`llvm::SplitModule(PreserveLocals=false)` partitions the optimized module into 4
(`QORE_AOT_SPLIT_PARTS`) balanced pieces along whole-function boundaries, codegens the
pieces concurrently on worker threads (each piece with its own `LLVMContext` via a
bitcode round-trip, since a `Value*` may not cross contexts, plus its own
`TargetMachine`), and `ld -r` partial-links the per-partition objects, in partition
order, back into one relocatable object.
`SplitModule` externalizes internal symbols, so after the merge qcc re-internalizes
the extras (ELF: `objcopy --localize-symbols`) to keep the split object
symbol-equivalent to the single-object build.

- The partition count is fixed, so the object depends only on the module: identical
  source gives a byte-identical qmod whatever the build's load, the machine's CPU count
  or the number of codegen threads. When the partition count followed the threads
  available (the jobserver tokens free at that moment, or the CPU count), 33 of 391 qlib
  qmods differed between two clean builds of the same source. Measured on DataProvider,
  the largest qlib module: 4 parts compile in 27.4 s on free cores against 39.3 s for a
  single object (16 and 32 parts: 25.5 s and 25.8 s), and 4 parts compiled one after
  another on one core take 43.3 s.
- The fixed partition count made split modules independent of the threads; it did not
  cover the objects of a batch compile (`qcc -c` with several sources), which still
  differed with the number of batch workers and between two parallel runs (7 of 262
  objects of an application batch): the IR of each `on_block_exit` handler was named from a
  process-wide counter, and the IR serialized into the object carries that name.  A
  handler is now named `handler_<n>@<function>`, numbered within the function it belongs
  to (`qore_ir_next_handler_name()` in `lib/QoreIRLowering.cpp`), and
  `examples/test/ir/AOTBatchDeterminism.qtest` compares serial and parallel batch objects.
- `--jobs=N` selects the maximum number of codegen threads (default: CPU count, capped
  at 32; `1` compiles the parts one after another). `qcc` propagates it to the backend
  via the `QCC_JOBS` environment variable. It never changes the output.
- Splitting is gated by a size threshold (`QCC_SPLIT_THRESHOLD`, default `50000`
  optimized-IR instructions — a CPU-speed-invariant metric) so trivially small
  modules are never split.  At `-O0` there is no default threshold: a module is split
  only when `QCC_SPLIT_THRESHOLD` is set, since the split cost more wall time, CPU and
  memory than it saved for 22 of 24 qlib modules of 60k-3.3M unoptimized instructions
  (qore#8906; measurements in the comment at `QORE_AOT_SPLIT_THRESHOLD_DEFAULT`).
- Concurrency is bounded by a **GNU make jobserver client**: qcc parses `MAKEFLAGS`
  and acquires tokens for the codegen threads; if no spare tokens are available (a
  saturated `make -jN`), it compiles the parts one after another on its own slot so
  a parallel build is never oversubscribed. The client supports both the make 4.4+
  named-pipe form
  (`--jobserver-auth=fifo:PATH`) and the older inherited-fd form
  (`--jobserver-auth=R,W` / `--jobserver-fds=R,W`); each qcc process owns one
  implicit job slot and uses extra codegen threads only for tokens it can acquire
  non-blockingly. This makes parallel codegen safe to leave default-on under
  `make -j`, and the tokens never change the output.
- `QORE_AOT_SIZE_DEBUG` traces the module instruction count and the split decision.
- On macOS a module is linked with its final path as its install name and without a
  debug map (`-Xlinker -S`): it is linked to a temporary file whose name has the process
  id in it, and its object files are deleted after the link, so the default install
  name and the debug map (object paths and modification times) made every link
  different. ELF modules have no soname and keep their debug information.

## User Module Build Behavior

`QORE_BUILD_AOT_MODULES` defaults to `ON`. The CMake build compiles user
modules to `.qmod` artifacts with `qcc` and installs those artifacts alongside
the source modules. Module lookup prefers the compiled `.qmod` over the `.qm`
when both are present in the same module location.

This makes the installed default fast while preserving source modules for
documentation, inspection, and development.

## Lowering And Fallback Policy

IR/JIT/AOT lowering must be fail-closed. Unsupported expressions,
instructions, or metadata combinations must produce diagnostics with enough
opcode, node, type, and source-location context to implement native lowering;
they must not silently emit `EXPR_TREE`, `GENERIC_EVAL`, or source fallback.

AOT artifacts require complete serialized metadata. Source text can be embedded
for diagnostics or inspection, but it is not a runtime fallback for missing AOT
metadata.

### Stack of the lowering

The lowering of a function recurses with the nesting of its statements and expressions, and checks the stack at each
statement and expression: it stops at the lowering stack reserve, and the function runs on the AST tier. The stack that
it needs is therefore the stack of one nesting level times the nesting of the code. `QoreIRLowering::lowerStatement()`
checks the stack, lowers only the simplest statements itself (expression, `@debug`, `break`, `continue`, `thread_exit`
statements) and dispatches the others: a block to `lowerStatementBlock()`, and each compound or other kind of statement
to a function of its own that is not inlined (`lowerIfStatement()`, `lowerForEachStatement()`, ...), so that a nesting
level has the small frame of `lowerStatement()`, the frame of the statement that it lowers and that of
`lowerStatementBlock()` for the statement's block. When one function lowered every kind of statement, a compiler that
does not share the stack slots of the cases of a function (Clang at -O0) gave it a frame of 3872 bytes, and a nesting
level of every kind of statement took 4992 bytes, against 2224 with GCC; now 1248-3200 bytes with Clang 21 and 1040-2240
bytes with GCC 13 at -O0, the most for a foreach statement with both (qore#8621).

`QORE_IR_LOWERING_STACK_STATS=1` writes, for each function whose statements `UserVariantBase::lowerIRFunction()` lowers
without an error (before the IR is verified), the stack from the start of its lowering to its deepest statement stack
check, as `IR-LOWERING-STACK: <name>: <bytes>` on stderr. It does not follow the lowerings that run in their own
`QoreIRLowering` (the bodies of block-exit handlers and background expressions), nor the lowerings of AOT compilation
and of top-level code; `qore/stack/ir-lowering-stack-per-level` checks with it that a nesting level of each of eight
kinds of statements takes at most 4KB.

### Lvalues

Every lvalue that `check_lvalue()` accepts is lowered to an lvalue path
(`extractLValuePath()` in `lib/QoreIRLowering.cpp`, executed by
`LValueHelper::navigatePath()`): a root (local, closure-bound, global, thread-local
or static variable, or a member of `self`), then navigation steps (a hash key or object
member, a list index) and `Cast` steps, which check the value navigated to so far as the
AST checks `cast<T>(lvalue)` and keep the position. Every operator that modifies an
lvalue, apart from the fast paths for plain locals and their subscripts, emits an
`LValuePath*` instruction; if the path cannot be built, lowering fails. Lowering emits no
AST-evaluated lvalue operation (`StoreLValue`, `AddAssignLValue`, ...): those only
evaluated the lvalue's AST, keys included, at runtime.

The fast paths for an element of a local container (`h{k} = v`, `l[i] = v`, `h{k} += v`) load the
container without a reference of its own, so that the store can change it in place. They lower the
key or the index before they load the container, as the AST interpreter evaluates it before it
resolves the container: a key expression that assigns the container variable
(`h{(h = x).firstKey()} = v`) then gives the container the store writes, and the container loaded is
not released before its use (`ContainerKeyAssignsContainer.qtest`).

A slice (a hash slice, a list slice or a range) is an lvalue only as the whole lvalue of
`remove` and `delete`, which take it as the terminal step of the path; `check_lvalue()`
rejects any other slice lvalue at parse time, and a key or index that is a list only at
runtime raises `ILLEGAL-SLICE` in every engine (`qore_check_lvalue_key_not_slice()`).

An expression statement is lowered as any other expression, also in a try block: the
operators that can raise an exception there are lowered with their own opcodes by
`lowerExprOpOrInvoke()`.

## Variables Other Threads Can Change

A global variable, and a local variable that is passed by reference or captured by a
closure (see `closure-bound-locals.md`), can be changed by other threads at any time.
The AST operators hold the variable's lock for the whole of an operation that reads and
writes it (`++`, `+=`, `-=`, ...), so no change made by another thread is lost, and they
read the variable again for every access. Every engine must give the same guarantees:

- IR lowering never lowers such an operation on such a variable as a load followed by a
  store (`isSharedVar()` in `lib/QoreIRLowering.cpp`). The compound assignment operators
  take the lvalue path (`LValuePathCompound`),
  typed integer pre- and post-increments and decrements take `IncrementLocalInt` (for a
  captured local, which every engine applies under the variable's lock) or
  `LValuePathUnary`, and the subscript fast paths (`isConstKeyHashSubscript()`,
  `isDynamicKeyHashSubscript()`, `isConstIndexListSubscript()`), which load a container,
  change it and store it back, only apply to plain locals.
- The IR interpreter caches no value of such a variable: `LoadGlobal` and `LoadClosure`
  read the variable every time, and `StoreGlobal` and `StoreClosure` only write it. Before
  this, a thread's loop incrementing a global worked on its own cached copy and overwrote
  the other threads' increments, and a loop polling a captured variable never saw another
  thread's write. Thread-local variables are not cached either (`LoadThreadLocal` reads
  the variable, `StoreThreadLocal` only writes it): the lvalue paths change a variable in
  place (`t.a = 1`, `t[0] += 1`, `push t, x`) without going through `StoreThreadLocal`, so
  a cached copy went stale (`examples/test/ir/ThreadLocalLValuePath.qtest`).

`examples/test/qore/threads/shared-var-updates` checks each of these operations from
several threads at once, and a loop seeing another thread's write, in every execution
mode and in a program compiled with `qcc`.

## Compound Assignment Results

A local or thread-local variable that only its own thread can change is changed by
loading it, computing the new value and storing it. The store applies the variable's
type, which can convert the value (an `any` or `auto!` variable stores a `hash<HD>` as a
plain `hash`, a `softint` variable stores 17.5 as 17), so the result of the operator must
be what the AST operator returns:

- `+=`, `-=`, `*=` and `/=` return the value the lvalue holds afterwards, as an assignment
  does (`x *= y` gives what `x = x * y` gives): when the result is used, the variable is
  read again after the store (`QoreIRLowering::compoundAssignmentResult()`), and the
  lvalue path's helper (`qore_rt_apply_lvalue_compound()`) returns the lvalue's value.
- `+=` on an untyped local, which can hold a reference, never reads the variable again: a read
  through the reference takes no lock of the change, and it comes after the destructors that the
  change ran. The operation and the store are marked instead (`QoreIRAddAssignValue`): the
  operation gives the value that the local takes (`qore_rt_add_assign_stored_value()`), and the
  store takes it as it is. A container that the operation changed in place, which is the node
  that the load gave, is not stored: the local held it already, and a destructor of a value that
  the operation replaced can have assigned another value, or a reference, to the local since,
  which stays, as in the AST interpreter. The operation removes
  the complex type of a container only if it becomes the value of an `any` or `auto!` local that
  held no list or hash: one that the local held is changed and keeps its type. It also copies an
  operand that is a container that a weak reference designates. A local of type `any` or `auto!`
  is marked also if the result is not used, as the store cannot tell the two cases apart. The
  marks are not serialized: `qore_ir_mark_auto_string_appends()` makes them again for the IR of
  an AOT image.
- The load paired with such a `+=` reads nothing if the local holds a reference: the operation
  gets the reference itself and reads the referenced lvalue as part of its change. This applies
  to every form of the load: a native cache with a reference flag, and a local read from the
  runtime stack, such as a top-level local, a weakly assigned local or one that a store copied
  (`QoreIRToLLVM::emitRuntimeLocalRead()`).
- The integer operators (`%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`) apply only to lvalues that
  accept and return an integer (`check_lvalue_int()`), which store the integer computed as
  it is, so they return the value they compute.

`examples/test/ir/CompoundAssignmentMatrix-*.qtest` check every operator on every kind of
lvalue, with typed and `auto` lvalues and operands, against the AST interpreter's output.

## IR Analysis And Optimization

Lowered functions carry transient facts for each SSA value: known type,
assigned state, NOTHING exclusion, and runtime representation. Assignment is a
separate fact from the declared type. In particular, a typed lvalue is not
assigned before its first write and becomes NOTHING again after remove/delete;
reference parameters retain reference assignment semantics while value reads
use the declared target type.

The LLVM `ListSize` lowering hoists typed-list data pointers only on the
nonempty path. A declared list may still be `NOTHING`, including a local that
is conditionally assigned inside an outer loop. The zero-size path carries a
null data pointer, which the loop's bounds check prevents from being read.
This preserves zero-iteration behavior without adding a check to each element
read. `AOTTypedForeachNothing.qtest` covers these locals, removed/deleted lists,
empty and populated lists, and sparse-list type errors across execution tiers
and source-stripped AOT artifacts.

`QoreIRAnalysis` provides normalized SSA-operand and normal-successor visitors,
plus reusable reachability, predecessor/successor, dominator, and natural-loop
analysis. Generic operands carry phi inputs and dynamic lvalue-path and slice
values, while the visitor also covers operands stored only in dedicated
instruction fields. The IR interpreter uses it for ownership use counts,
preventing dedicated instruction fields from diverging from generic operand
handling.

LLVM call-argument cleanup must preserve a temporary while its SSA value has
remaining uses. Virtual implicit arguments can share one mapped value across
several calls, as in `map (f($1), g($1)), (map make($1), xs)`. Only the final
use may pass the temporary's cleanup slot to a consuming call helper; earlier
calls borrow it. `AOTSharedMapArgs.qtest` covers this lifetime through calls,
branches, duplicate arguments, and exception unwinding.

The first generic optimization built on this layer is conservative scalar
loop-invariant code motion. It moves only native scalar constants, proven
assigned and non-NOTHING non-reference IR-only local loads, and non-throwing
native scalar operations. A local written in the loop is never hoisted. Loops
must have a unique unconditional preheader, and the preheader must precede the
loop in IR block-list order while the LLVM emitter still resolves ordinary SSA
operands in that order. Every hoisted result must have only repeated,
non-consuming scalar users inside the loop. Loads are not hoisted across calls
or other operations that can invalidate interpreter local slots. These rules
preserve the runtime ownership and assigned-state lifetime represented by each
SSA slot. The post-optimization verifier is mandatory for both runtime and AOT
source lowering. `QORE_DISABLE_IR_LICM=1` disables only LICM, while
`QORE_DISABLE_IR_OPT=1` disables all IR passes; `QORE_IR_OPT_STATS=1` reports
analyzed loops and hoisted instructions.

After LICM, a same-basic-block scalar pass forwards repeated loads of IR-only
locals and eliminates repeated native scalar constants and arithmetic or
comparison expressions. Load forwarding requires the value facts to prove an
assigned, non-NOTHING native `int`, `float`, or `bool`; declared type alone is
not sufficient. Explicit local writes invalidate that local, while references,
calls, lvalue operations, scope exits, and other operations that can mutate an
unknown local invalidate all available loads. Discovery is cancellation-safe
and no definition is erased until all replacements have been selected. A value
is merged only when every consumer is a non-consuming scalar operation or an
IR-only local store; call arguments, runtime-visible stores, phi inputs, and
lvalue paths retain distinct SSA ownership. Set `QORE_DISABLE_IR_CSE=1` to
retain the unoptimized same-binary path; the `QORE_IR_OPT_STATS=1` output
includes forwarded-load and eliminated-expression counts.

Work an engine does on its own behalf in the thread of a call (the IR interpreter's
analysis of a function on its first IR call, compilation) is never a cancellation point
that raises: a thread whose cancellation is pending, such as cleanup code that caught
`THREAD-CANCELLED`, gets the exception at the program's next check point (a loop, a
blocking call), as with the AST interpreter, not from the entry of a function that one
engine happens to analyse there (`examples/test/ir/PendingCancellationFirstCall.qtest`).

The optimizer also replaces a conditional branch whose SSA condition is a
literal boolean with an unconditional branch. It deliberately leaves the
unreachable block and phi structure intact; native backends remove that code,
while the IR interpreter avoids repeated condition dispatch in constant-path
loops. `QORE_DISABLE_IR_CONST_FOLD=1` retains the conditional form for
same-binary comparisons, and optimization statistics report folded branches.

Recognized builtin and pseudo-method operations also carry a stable
`QoreIRIntrinsic` identity. The builder assigns the identity when it creates a
resolved pseudo call, and artifact readers reconstruct it once from serialized
method metadata. Interpreter and LLVM fast-path selection dispatch on this
identity instead of repeatedly comparing class and method names. Runtime name
dispatch remains the fallback for unresolved or unsupported calls and retains
precedence for objects and hash-like values whose members can override pseudo
methods.

The IR interpreter also computes a transitive external-cache effect summary for
resolved direct user-function calls. Local writes to globals, thread-locals,
closures, references, and unknown call forms remain immediately effectful.
Known direct-call edges are solved to a fixed point, so pure recursive call
components are recognized without recursive-analysis guesses. Missing callee
IR, reference arguments, direct methods, and closures remain conservative. The
summary is published atomically after the complete reachable call graph is
known; until then callers invalidate caches as before.
`QORE_DISABLE_IR_EFFECT_SUMMARY=1` keeps the conservative direct-call policy for
same-binary comparisons, and `QORE_IR_EFFECT_SUMMARY_STATS=1` reports each
resolved graph's size and result.

The reads of a local list's elements in a counted for or while loop lose their
index check (`qore_ir_specialize_bounded_typed_list_reads()`) only if the loop's
bound is the list's size read where the loop starts: the `ListSize` and the load
of its list are in the loop's own blocks, or in its preheader followed there only
by instructions that cannot run code or change a list, the index steps by one,
and neither the list nor the index is a top-level local (which code that names
it, such as a destructor, can change) or a closure's.  A size stored before the loop (in a variable, in the start value of an
index that counts down, or by an outer loop) is not the list's size when the loop
starts, as code between can change the list; such a loop checks the index of each
read.  The rule is checked on the IR as the pass sees it, not on the lowering's
reasons for hoisting a size, and loop-invariant code motion leaves the size and
the load of a loop with such reads where the pass found them (a debug build
asserts it at the end of the optimization).  No temporary scope that is open at
the load may end between the load and the loop.  The pass moves a size and a
load that are in the loop's blocks to its preheader before it changes any read;
if the move is switched off (`QORE_DISABLE_IR_BOUNDED_LIST_SIZE_HOIST`) or
cancelled, the reads keep their checks.

Native code reads such a loop's entries from a copy of a list that a weak
reference designated before (`qore_rt_list_loop_source()`), taken where the
size is read and released with the temporary scope that holds that read: a
while or for loop whose size the lowering reads before it
(`qoreIrHoistLoopInvariantValues()`) is a scope of its own, so the load's
reference and the copy end with the loop.  A size that the pass moved in front
of another loop, such as a do-while loop, is held until the enclosing scope
ends; the values are the same.  An exception that a native operation in the
loop's body raises leaves the loop without releasing the scope, so the copy is
then released by the try statement's scope or at the function's end.  A long
list's copy thus takes its memory once per loop for that time.  A debug build
asserts at each read of a copy that its scope is open.
`ir/IRLoopSourceCopyLifetime.qtest` checks the loops' values, the destruction
of a list's objects and a push after a loop in every execution mode and in qcc
executables.

## Validated Registries

The current implementation relies on explicit registries for extension safety:

- Opcode metadata is validated before IR verification.
- IR expression lowering uses explicit claim predicates; a handler that claims
  a node must either return IR or report why native lowering is impossible.
- AOT expression-slot, expression-node, and instruction-group registries are
  validated before serialization; unknown instruction subclasses fail
  serialization with the dynamic C++ type name.
- JIT runtime helpers are listed in one registry in `JITRuntime.cpp`; the JIT
  validates names, addresses, and duplicates before registering ORC symbols.
- Type-spec match dispatch validates complete, duplicate-free coverage of the
  closed built-in `q_typespec_t` set before dispatch.

## Current Hardening Rules

- Runtime-only changes should not force all `.qmod` files to rebuild. The
  `qcc-format` stamp tracks sources that affect emitted qmod format or compile
  semantics.
- Split-directory module qmods must live beside their resource files so
  `get_script_dir()` remains valid during AOT initialization.
- AOT local-slot tables preserve IR local slot IDs for deferred handler
  execution.
- Expression-tree member defaults are materialized after constants are
  registered so class and namespace constants can be referenced safely.
- `.qo` metadata preload creates declaration shells only; it must not execute
  user code during compile-time name/type resolution.
- Batch AOT registration must keep cross-session barriers: shells, type/base
  resolution, constants, members, functions, then final class fixups.
- A constant whose `__const_init` did not populate it at load must be
  recoverable from its first read, and a read that cannot recover must report
  why the initializer failed rather than only that the value is missing. See
  [`aot-constant-init-recovery.md`](aot-constant-init-recovery.md).

## Exception Source Locations

AOT-compiled code reports the source file and line of an exception and of each
call stack frame as AST execution does, with or without debug info and source
text. Each source location is a constant `QoreProgramLocation` in the image,
one per distinct location of the module (`QoreIRToLLVM::getAotLocationConstant()`),
and the code stores its address in the thread's runtime location when the line
changes, as JIT code stores its location pointer; the location does not depend
on the AOT context the code runs with, so code that runs with its caller's
context (a context-independent fast entry) reports its own lines. Every direct
call of user code and every call that the code runs inline as a summary of the
callee's body pushes the callee's frame; see "Frames of native calls" in
[`call-stack-publication.md`](call-stack-publication.md).

## Exception Cleanup Dominance

LLVM `invoke` results that own Qore references may be cleaned up directly from
SSA only when the defining block dominates every cleanup use. The general path
therefore keeps the safer cleanup-alloca representation unless dominance is
proven.

Do not relax this rule without a real dominator-tree or equivalent
scope/finalization design. See
[`aot-eh-cleanup-dominance.md`](aot-eh-cleanup-dominance.md).

## Publishing Locals Before Block-Exit Handlers

Before compiled code runs the `on_exit`, `on_success` or `on_error` handlers of
a block (at a scope exit, including the exit of a `try` block, and on the
exception paths), it publishes the locals it caches in LLVM allocas to the
runtime local stack (`syncLocalsToRuntimeForHandlers()`) and seeds the native
handler slot cache (`beginNativeHandlerSlotCache()`). Only a local whose alloca
is authoritative may be published. A weak-assigned local (a `foreach` variable
that is not IR-only, or a local assigned with `:=`) lives on the runtime stack:
every store writes it there, every load reads it from there, an lvalue-path
operation on it (`item.key = v`, `item[i] = v`, `delete item.key`,
`item += v`) changes only the runtime value, and its alloca is never reloaded.
Both functions therefore skip it, as they skip closure-use locals. Publishing
its alloca lost every in-place change made in a `try` block of a function with
a handler, and gave the loop body's own handler the old value
(`AOTWeakLocalHandlerSync.qtest`).

## Block-Scoped IR-Only Local Lifetime

An IR-only body local never has a runtime local-stack entry: the call wrapper
skips it and `StoreLocal` neither instantiates nor publishes it. In LLVM code a
boxed IR-only local that is neither a fast-entry parameter nor backed by a
pre-instantiated cleanup slot owns its current value in its local alloca; every
write that replaces that value stores an owned reference.

Two rules keep its lifetime lexical, matching the AST interpreter:

- `UninstantiateLocal` releases the local at every scope exit (normal end,
  `break`, `continue`, `return`, exception cleanup): it drops the owned alloca
  value and the local's cleanup slots and resets the alloca, but touches no
  runtime stack slot. The lazy-instantiation path, which pops a runtime stack
  entry, must never handle these locals: it returns early for a local that
  `StoreLocal` did not instantiate, which delayed destructors to function exit.
- Ownership is registered when `preCreateLocalAllocas()` creates the alloca,
  before any block is lowered, not when the first owning store is lowered.
  Blocks are lowered in layout order, so an exit can be lowered before a store
  that executes ahead of it (a `return` or `throw` after a `switch` whose case
  assigns the local); its inline cleanup would otherwise omit the local and leak
  the value.

Body locals of an object type (a class, `object`, also optional: `*Class`) keep their value in
IR storage (`QoreIRFunction::real_reference_locals`), as `auto` and container-typed locals
holding objects do, so destructor timing depends on these rules. A variable on the runtime
stack marks the object it holds with a real reference (`check_lvalue_object_in_out()`), which
tells the collector that the object is reachable from a stack, so that releasing another
reference to it needs no collection decision (see `design/dgc.md`). IR storage held a plain
reference: an object in a recursive graph held only by IR storage (a Queue that the values
pushed to it refer to) made the collector decide at every release of a reference to it, and a
loop over such an object ran 1.5 times the instructions of the runtime-stack variable. The
engines therefore mark the object an object local holds with a real reference from its storage:
the IR interpreter's slot cache (`IRLocalSlotCache::set()` marks, `release()` releases with
`realDeref()`; the frame's object slots are `interpreter_real_slots`) and native code
(`qore_rt_object_slot_replace()` for a store, `qore_rt_object_slot_release()` for a scope exit
and the exit release, where the table form tags the entry of the cache of an object local with
`QORE_FRAME_ENTRY_OBJECT` for `qore_rt_cleanup_run_frame()`). The object has a real reference exactly
while the local holds it, released in the same order as the value; a parameter stays on the
runtime stack. A body local of no type (`auto`, `any`) that is IR-only stays in `ir_only_locals`, so the
optimizations keyed on that set still apply to it, and the object it holds is marked too
(`QoreIRFunction::real_reference_ir_only_locals`): its value is checked at run time by the same helpers
(and by `qore_rt_element_local_replace_real()` for the variable of a foreach loop), and the writes to IR
storage that bypass them (fused int updates, in-place string appends and list pushes, typed foreach)
never replace an object (they apply to int and string locals, and to a local holding a list).
`ObjectLocalRealReference.qtest` checks the counts against the AST interpreter's. A third rule
completes the lexical
lifetime of IR-only locals: when a function is left, the values they own are released last
local first, as the AST interpreter releases the variables of a frame. When an exception leaves
the function, IR-only locals and runtime-stack locals are released together in one sequence, last
declared first: releasing all IR-only locals before the runtime-stack locals ran destructors out
of the AST order (a destructor that unlocks a lock held by an `AutoLock` released first raised
`LOCK-ERROR`). The IR interpreter's `SlotCacheCleanup` and `cleanupLocalCaches()` walk the slots
in reverse, a local's slot being assigned where it first appears, and release a runtime-stack
local at its slot (`releaseFrameRuntimeLocal()`, using `QoreIRFunction::interpreter_slot_locals`).
That map holds only the function's own body locals: a parameter is released by the caller after the
function's handlers, and an `on_block_exit` handler or closure body run as an IR function of its own
has slots for the locals of the function it belongs to, which that function's handlers still read
(releasing them there emptied them before an outer `on_error` handler ran).
Native code builds the sequence in `QoreIRToLLVM::getExitReleaseSequence()`: body locals in
declaration order, an owned IR-only cache as an alloca and a runtime-stack local as its `LocalVar`
(its native cache allocas follow it, so they are released before the runtime slot is cleared by
`qore_rt_clear_local()`). The inline form releases the sequence in reverse; the table form
(`qore_rt_cleanup_run_frame()`, used above `getExitPhiBudget()`) has it in order, as a
constant table of the slots in the cleanup frame (see below) with a runtime-stack local tagged
`QORE_FRAME_ENTRY_LOCAL`, and releases it last entry first. The inline form
includes runtime-stack locals only at an exception exit; the table form, shared by every exit,
includes them always, and a local already released at a normal exit is released again as no value.
AOT images retain all body-local identities in declaration order for closures and handlers. The
standard entry can own an unshadowed function-root local in native storage when IR analysis has
proved it private and the function was compiled without debugger access. The image marks such a
local with `QORE_AOT_BODY_LOCAL_NATIVE_ONLY`. The runtime wrapper omits its stack slot and native
cleanup releases the owning value at its declaration's place in the sequence. A callback inspecting
that frame from another Program can still see the declaration as unavailable. An image without
the ownership flag uses the full instantiation list.

For body locals that require stack slots, AOT cleanup releases each value in turn using
`qore_rt_clear_local_aot()` or a slot lookup in the table form. A later runtime-stack local may
hold a closure that owns an earlier local, so leaving these releases to the wrapper's final stack
teardown could change destructor order.
Closure-bound body locals are in the sequence too, in JIT and AOT code: one that the frame
instantiated is popped from the closure stack at its place (`qore_rt_pop_closure_var()`, tag 3 in
the array form, which looks it up in the current frame only), so that a closure still holding it
keeps it and releases its value with an exception sink when the closure is released; one that the
caller instantiated (`pre_instantiated_locals` of a function entered by `evalTiered()`) only loses
its value if no closure holds it (`qore_rt_clear_local()`), as the caller pops it. AOT code knows a
closure-bound variable only at runtime: the array form reads it from the context at the function's
entry (`qore_rt_aot_local_var()`). Left to the frame boundary, such a variable was released after
the frame's other locals and without an exception sink, which lost an exception raised by a
destructor (a debug build aborted). The IR interpreter clears a closure-bound slot's variable at its
place when no closure holds it; its frame instantiation cleanup pops it afterwards. Native code
lowers the `UninstantiateLocal` of a closure-bound block local as `qore_rt_pop_closure_var()`,
which checks at runtime that the current frame has the variable: the store that instantiates it
records nothing at lowering time, so that the variable of a foreach statement bound by a closure
was released neither at the end of the statement nor by its exception cleanup. A foreach over a
reference releases its loop variables on its exception path too.

The value a foreach statement iterates is released at its place as well: the AST interpreter
releases it when the statement ends, after the locals of the loop body and before the loop
variable and the locals declared before the statement. `computeSlotIdsAndEmbed()` records, for each
instruction creating such an iterator, the slots of the locals referenced before it in layout order
(not the next slot to assign: a later run of the pass keeps the slots of an earlier one), and the
loop variable's slot if it is the first assigned after it
(`QoreIRFunction::interpreter_iterator_slot_boundary`). The IR interpreter's `SlotCacheCleanup`
and `cleanupLocalCaches(false)` release an iterator after the slots from that boundary on
(`IRActiveIterator`, `releaseActiveIteratorsFrom()`), and the iterator guard only those left.
Native code places the iterator's cleanup alloca in the exit sequence before the first body local
whose slot is from the boundary on (`positioned_iterator_allocas`, tag 4 in the array form, released
with `qore_rt_iterator_cleanup()`); an exception exit's statement cleanup then leaves it
(`emitExitStatementCleanup(..., exception_exit)`). The array form of the iterator release
(`prepareIteratorCleanupArray()`) has a second array of the iterators without a place
(`iterator_cleanup_unpositioned_array`), which an exception exit uses, so that an exit emitted after
the array was prepared (an exception raised by a call or a runtime error in the loop body) places
the iterators as the others do.
`ExceptionExitLocalOrder.qtest`, `ClosureLocalExitRelease.qtest` and
`ForeachExitIteratorOrder.qtest` check the AST order in every mode, a qcc executable included.
`IRBlockScopedObjectLifetime.qtest` and `ObjectLocalLifetime.qtest` check exact
constructor/destructor order for these shapes in every tier and in AOT (block exits, loops,
returns, exceptions within and across functions, reassignment, `AutoLock`, recursive graphs).

### References taken by compiled code

Each reference taken to an object and released is a dereference, and the dereference of an
object in a recursive graph is a garbage-collection decision that takes the object's locks. The
engines take no reference the AST interpreter does not take:

- a temporary argument that a call consumes is released right after the call's argument list is
  built, before the call (`clearConsumedArgCleanups()`; the IR interpreter passes the arguments a
  method call consumes the same way): released then, a temporary object is linked to nothing yet,
  and its dereference needs no collection decision, while the list's release after the call can be
  one (giving the temporary's reference to the list made an AOT loop pushing such values 13%
  slower); a constructor called from compiled code gets its argument list as a temporary
  (`execConstructor(..., tmp_args)`) instead of copying it;
- a temporary stored in an IR-only local, its only use, gives its reference to the local;
- in the IR interpreter, a load of an IR-only local whose only use is the base of a method call
  in the same block, with no write to the local between, borrows the local's value when it is an
  object (`interpreter_borrowed_bases`). A container is never borrowed (code receiving one with a
  single reference can take it over or change it in place), and neither is an argument (a direct
  or inlined call can take its argument's slot over as its parameter;
  `BorrowedLocalArguments.qtest`).

A value read from a variable without a reference of its own (native code reads the local cache
this way, and the IR interpreter the base of a method call) is borrowed from the variable, and a
write to the variable releases it. The AST interpreter evaluates every argument of a call and the
receiver of a method call into a value of its own, so an argument that assigns the variable read
for an earlier argument or for the receiver (`f(t = new T("a"), t = new T("b"))`, `f(t, t = x)`,
`o.m(o = new T())`, `o.m(remove o)`) leaves the value read intact.
`qore_ir_find_local_reads_overwritten_before_use()` finds the reads (LoadLocal, and StoreLocal,
whose value is the variable's) that a write to the same variable (`qore_ir_get_written_local()`,
which includes lvalue paths rooted at it; in a function that creates a reference, any call) can
release before a use, through guards and Phis, on a path that does not execute the read again.
Native code takes a reference of its own for each of them (`overwritten_local_reads`), released
as a temporary's, and the IR interpreter borrows none of them as a method base. The AST interpreter
holds a reference to a receiver read from a variable or a container while the call's arguments
need evaluation (`QoreDotEvalOperatorNode::evalImpl()`). `LocalReadOverwrittenBeforeUse.qtest`.
In the same way it holds a reference to a callable read from a variable while the arguments of a
call through it need evaluation (`CallReferenceCallNode::evalImpl()`: `c(c = NOTHING)`,
`c(c = other)`), and to a list or hash read from a variable while the index or key of `[]` or `{}`
needs evaluation (`QoreSquareBracketsOperatorNode::evalImpl()`,
`QoreHashObjectDereferenceOperatorNode::evalImpl()`: `l[(l = x).size() - 1]`,
`h{(h = x).firstKey()}`), and to a sequence read from a variable while the indexes of a slice
need evaluation (`QoreSquareBracketsRangeOperatorNode`: `l[0..(l = x).size()]`, also as the source
of a functional operator); the compiled modes evaluate these operands into values of their own.
`OperandAssignedByArgument.qtest`.

The AST interpreter gives the temporary arguments of a call to the callee's parameters, which
it releases last parameter first when the callee returns. The compiled modes release the
temporaries a call consumes in the same order: native code and the IR interpreter release them last
argument first after a call that does not take them over (`QoreIRToLLVM::releaseConsumedCallArgs()`,
the interpreter's `releaseConsumedCallArgs` and `consumeLastUseCallArgSlots()`), and a Phi of
temporaries that are used by the Phi once, and otherwise only before it in their own block, takes
their references over, so that it is a temporary the call consumes too
(`interpreter_phi_takes_incoming`; native code: `consumable_phis`, whose cleanup slot takes the
incoming temporary's slot over at the end of each predecessor). The native slot is created when the
Phi is lowered, before the statement's `DiscardTemps`, and the decision for each incoming value is
made in the fixup pass, when every block is lowered: the blocks of a nested `?:` or `??` that give an
incoming value are lowered after the outer Phi, whose temporaries otherwise were released at the next
iteration of a loop. An incoming value with no cleanup slot of its own gives the Phi's slot a
reference of its own. In the IR interpreter every Phi's slot owns its value, so every Phi is a
temporary. `CallArgumentReleaseOrder.qtest`.

A Phi whose every incoming value is a constant, another such Phi, or a read of a plain local
(`qore_ir_is_plain_local_read()`: not closure-bound, top-level or of a reference type) that is not
in `overwritten_local_reads` and whose local is neither weak-assigned nor an IR-only `foreach`
element, is a borrowing Phi in native code (`borrowing_phis`, #5578) when it is not a loop header's
Phi nor among its own incoming values, no use consumes or releases its value (a call argument,
`CopyCallArg`, `Decref`, also through a guard), and any Phi that uses it is a borrowing Phi too: it
is neither consumable nor owning, so it has no cleanup slot and is a plain LLVM PHI of the borrowed
values, as the receiver of `a.m()` is the borrowed read itself, and `(c ? a : b).m()` in a loop no
longer takes and releases a reference at each evaluation. The values stay valid until the Phi's last
use: a write between a read and a use of the Phi (also through a closure, or in a function that
creates a reference, any call) makes the read a reference of its own, which excludes the Phi; a read
through a reference that the local holds owns its value in its read slot. A weak-assigned or element
local is excluded because the hold of a weak reference's object during a call is set up only for a
read that is itself the receiver. A Phi given to a call keeps its consumable slot, as does a Phi used
by one that is not borrowing, so that the outer Phi of `g(x ? f() : (y ? a : b))` releases the value
of `f()` when `g()` returns (qore#8312). A function with opaque AST local access has no borrowing
Phis; `QORE_DISABLE_JIT_BORROWING_PHIS` disables them. `PhiBorrowedReceiver.qtest`.

When an exception leaves an expression, the AST interpreter unwinds its evaluation: the arguments
of each call (and the elements of each list or hash literal) evaluated before the exception are
released with their argument list, first argument first, the innermost call's first, and an
operand that an operator holds is released as the operator is unwound; a receiver (the object of a
method call, the container of `[]` or `{}`, the value of a cast, the callable of a call
through a call reference) is held by the statement (`QoreStatementTempScope::holdReceiver()`) and
released when it ends, last held first. The compiled modes register a statement's temporaries as
they are created and release them last registered first, which gave another order
(`f(new T("a"), new T("b"), thr())` destroyed `b` first). `qore_ir_build_exception_release_groups()`
classifies each value used once by the instruction that uses it: an argument list (the arguments of
a call, the elements of `MakeList`/`MakeHash` and the typed container constructors; the incoming
values of a Phi in an argument list take the Phi's class), a receiver, or released on its own; and
`qore_ir_order_exception_release()` orders a statement's temporaries for an exception: the lists
last started first, each first registered first, then the receivers, last registered first. The IR
interpreter orders the temp scopes it drains for an exception (`IRCleanupSlots::orderForException()`,
from `cleanupToTempScope()` and `cleanupValues()` when they release for an exception); native code
releases the temporaries of the raising statement in that order on the edge to an in-frame handler
(`getExceptionEdgeTarget()`), and, for an exception leaving the function, on a per-site edge to the
error return when the order of the temporaries that can run a destructor (a value whose type can hold
an object, `QoreTypeInfo::needsScan()`) differs from the error return's (`finalizeOrderedErrorReturnEdges()`,
once the function is lowered, which also orders the temporaries that the statement registers after the
check and that a loop containing the check stores and does not release before it comes back to it; the
edge releases the iterators of the statement's
functional operators first; a statement with more than 256 temporaries keeps the error return's
order, as each exception check orders the temporaries registered before it).
`ExceptionTempReleaseOrder.qtest`.

The temporary operands of an operator live until the end of the statement in every mode (qore#5712:
`f(new T("a") == new T("b"), g())` destroys `b` and `a` after `f()` returns; see
`design/temporary-lifetime.md`).  A slice releases its sequence when it returns, and a functional operator
(`map`, `select`, `foldl`, `foldr`, map-select and the hash `map` operators) holds its source until it
returns. The compiled modes release a statement's temporaries when the statement ends unless an
instruction releases them earlier, so the lowering emits `ReleaseOwnedTemp` for the sequence of a slice
that is a call once the slice has been made (`qore_ir_release_operator_operand_temps()`; the slice holds
no reference to the sequence, and a sequence whose type cannot hold an object is skipped), and for the
value of
the source of `map`, `select`, map-select and the hash `map` operators once the operator is lowered
(`QoreIRLowering::FunctionalSourceRelease`, which records the source's value in `lowerExpression()`;
the iterator of the loop holds a reference of its own). Only a temporary list is released (a call, a
slice or another functional operator of a list type; for a fused pipeline, its base source): over a single value the compiled modes give the value itself, and a
fold gives one of its source's elements without a reference of its own, so the source of `foldl`
and `foldr`, and a source of another type, stay with the statement. `ReleaseOwnedTemp` releases a
value only when the frame owns it as a temporary, so an operand read from a variable is left alone.
The release is not a use of the value for the optimizations that count uses: an AOT aggregate-return
projection of `exists f()` or `elements f()` makes the call give the operator's value, so no
aggregate is made, and removes the release with the value (`qore_ir_fuse_aggregate_return_projections()`;
counted as a use, it left the call with two uses, which no projection takes).
The elements of a list or hash literal that are temporaries are released once the container holds
them (`releaseContainerElementTemps()`), as the AST interpreter's holders are, so the container's
references are their only ones. The value of a functional operator can be its source's (over a single
value `map` gives `$1` and `select` the value itself, the same IR value) or one of its elements (the
accumulator of a fold), so when the source is not known to be a list, and for every fold, the
operator's value gets a reference of its own (RefSelf) before the source is released
(`lowerWithSourceRelease()`); a value of a type that is never a node (`int`, `float`, `bool`) gets
none, as it holds no reference to the source (a string or a date can be the source's own node). The
elements that a fold's accumulator has passed are still released when the statement ends (the first
element the accumulator takes and the accumulator Phi are temporaries of the statement), which can
change the exception a caller catches: in `f((foldl $2, mk()), thr())` where the destructor of the
first element throws, the AST interpreter catches the destructor's exception and the compiled modes
`thr()`'s. The IR interpreter releases the last element of an iterator loop when
the iterator is exhausted, as native code does (the next `qore_rt_iterator_next()` call releases the
previous element and stores NOTHING when it is done). An exception that leaves a fused pipeline for a
handler of the function releases the pipeline's iterator and base source in a cleanup block before
the handler runs (`emitForeachExceptionCleanup()`), as the AST interpreter's functional iterators
release them when the exception unwinds them.

On the path of an exception, the IR interpreter releases the temporaries with the exception's sink
(`cleanupValues()`, `cleanupToTempScope()`): an exception raised by a destructor is added to the one
raised, as the AST interpreter adds it when it unwinds its holders; a null sink lost it and made
`execDestructor()` assert in a debug build.

The runtime frame wrapper (`execJITWithDeopt()`) pushes the body locals of a native function that
need runtime storage (not IR-only, not closure-bound) on the thread's local variable stack and pops
them when the function returns, so native code only clears such a local at the end of its scope
(`qore_rt_uninstantiate_local_aot()`). A direct AOT fast entry, which compiled code calls without
the wrapper, pushes them itself (`emitLocalInstantiation()`) and therefore pops them when it returns
(`qore_rt_pop_local_aot()` from `emitLocalUninstantiation()`); clearing them left one entry on the
stack for each call, and the lookup of a top-level local, which walks the stack, made a top-level
loop of such calls quadratic. `RuntimeLocalStackBalance.qtest` checks the stack's size
(`qore_test_local_var_stack_size()`, a test hook) around loops of calls in every mode.

The native cache of a local on the runtime stack is retained by the local's reload tracker. A
store releases the tracker's reference before the runtime assignment releases the variable's, so
the value replaced is destroyed by the assignment, as with the AST interpreter. The tracker is
created by the first store lowered when it does not exist yet, also for a reload-exempt local
(`clearLocalReloadTracker(..., honor_reload_exempt = false)`, as the retain after the store
creates it): a store executed again in a loop otherwise left the value it replaced in the tracker
until the next store or the function's exit (`ObjectLocalLifetime.qtest`, `reassign_loop`). An lvalue
path operation on a local clears the tracker with the eligibility of the reload that follows it in the
same way, or an operation executed again found the tracker holding the container it reloaded the last
time, which made the container look shared to the next change.

`benchmark_exec_modes.qr` (object_local, object_list_index, new_object_member, builtin_method,
queue_cycle) measures these patterns in every mode.

## Large Int Ownership in Fused Local Updates

With NaN boxing an int outside the 48-bit immediate range is a heap node, so any
code that produces a boxed int must give that reference an owner. Fused local
int updates (`AddAssignLocalInt`, `IncrementLocalInt`) follow `StoreLocal`:

- LLVM code hands a boxed result to whatever owns the local's value: the alloca
  of an IR-only local or fast-entry parameter (releasing the value it replaces),
  or the pre-instantiated cleanup slot the alloca borrows from. For a
  runtime-stack local the alloca only caches: an immediate is stored as is, a
  heap node is retained by the local's reload tracker with the usual deferred
  release, and the runtime assignment takes its own reference.
- The IR interpreter releases the slot-cache value it overwrites, uses the
  transferring assignment helpers so the variable consumes the new value, and
  registers the result slot for cleanup.
- An operand that a fused instruction only reads (the source of `AddAssignLocalInt`,
  both operands of `BranchIfLtLocalInt`) keeps its value: its slot may only cache the
  value the variable holds (as `LoadLocal` caches it), never the int it is read as, or an
  `int` local with no value would read as 0 afterwards; the slot of an IR-only local that
  the cold path marks instantiated is the variable itself
  (`examples/test/ir/FusedIntOperandValue.qtest`). `AddAssignLocalInt` takes only `int`
  sources, and neither instruction takes a reference-typed local, which reads as the
  referenced lvalue; `LoadLocal` does not cache the value of a local holding a reference
  (`examples/test/ir/ReferenceLocalRead.qtest`).

### Locals of no reference type that hold a reference

A local of a type that can hold a reference (`auto`, `any`, no type) holds one whenever a
value that is a reference is stored in it: an assignment of `\x`, of a reference element of
a container (`auto r = h.r`), of a reference returned by a call, or an argument `\x` given
to such a parameter. The AST interpreter then reads and writes the referenced lvalue
through the variable. The engines keep the same semantics without slowing locals that never
hold a reference (`examples/test/ir/ReferenceLocalReach.qtest`,
`examples/test/ir/ReferenceLocalStorage.qtest`):

- `QoreIRFunction::computeReferenceStoreLocals()` (QoreIRVerifier.cpp, run first in
  `computeIROnlyLocals()`) finds `reference_store_locals`, the locals that a `StoreLocal`
  may give a reference: a stored value whose definition is not an opcode that never gives
  one (`qore_ir_opcode_never_gives_reference()`: constants, loads of variables, new
  containers and objects, arithmetic, comparisons, conversions, `ListPush`...; an `Invoke` is
  judged by its opcode), followed through `Phi`, guards, `RefSelf` and `AddAssignAny`, whose
  value is its right operand as it is when the variable has no value (`auto t; t += h.r;`,
  `doPlusEqualsOnLValue()`; `qore_ir_opcode_forwarded_operand()`). They are
  reference-capable (`localMayHoldReference()`, the `is_ref` of their instructions), which
  keeps the optimizations keyed on `is_ref` away from them. Adding an opcode that can give a
  reference to the never-gives list is a correctness defect; leaving one out only costs
  speed. A debug build of the IR interpreter asserts that a plain store to an IR-only local
  that is not a reference slot local never stores a reference, which catches such a defect
  in the IR test suite. The values that the analysis finds never to be a reference
  (`non_reference_values`) let native code skip checking the value stored to a local with a
  reference flag (ex: a string constant).
- The variable of a foreach loop is given each element as it is (`AssignmentMode::Element`);
  an element can be a reference, which the variable reads through. As in the AST
  interpreter (`ForEachStatement`), the assignment of an element to a variable that holds a
  reference, given by an earlier element, assigns the referenced lvalue, in the IR
  interpreter and in native code (`qore_rt_element_local_replace()`). A loop variable that
  is also assigned in the loop is in `reference_store_locals` if an element can be a
  reference, and stays on the runtime stack.
- The value of an assignment or of `+=` to a variable of no type is the value the variable
  holds afterwards, as it is, which is the reference that a reference value made it hold;
  reading the variable again gives the referenced value instead. Such an assignment whose
  value is used is lowered as an lvalue path operation when the value assigned can be a
  reference (`QoreIRLowering::assignmentValueMayBeReference()`).
- A body local of `reference_store_locals` that would otherwise be IR-only, in a function
  that creates no reference, is a reference slot local (`reference_slot_locals`): it keeps
  its value in IR storage as an IR-only local does (the slot of the IR interpreter, the
  native cache), and a reference it holds is that value. A read reads the referenced lvalue
  with `qore_local_reference_eval()`, which evaluates the reference's lvalue expression as
  `LocalVarValue::eval()` does (never `ReferenceNode::eval()`, which resolves it as an lvalue
  and creates a missing hash key); a store that is not the local's declaration
  (`initial_assignment`) assigns the referenced lvalue through an `LValueHelper` on the
  reference (the IR interpreter; `qore_rt_reference_slot_write()` in native code), and the
  local keeps the reference. No variable of the function can be the referenced lvalue, as a
  reference to one is created only by `\var` in the function. Reference slot locals are not
  in `ir_only_locals`, so the IR optimizations keyed on that set (CSE, LICM, native SSA
  promotion, CoW pairing), which take an IR-only local's storage to be its value, leave
  them alone; the engines and the instantiation lists treat them as IR-only
  (`hasIRStorage()`, `areAllBodyLocalsIROnly()`), and the debugger clears them with
  `ir_only_locals`. Every other local of `reference_store_locals` stays on the runtime
  stack, whose variable follows the reference.
- Native code (JIT, tiered, AOT) keeps a reference flag for each local that can hold a
  reference and whose cache it owns (`QoreIRToLLVM::usesReferenceFlag()`): a parameter of
  such a type, a local of `reference_store_locals`, and any such local of a function that
  creates a reference. The flag is an i8 alloca that is never given to a helper, so the
  optimizer promotes it to a register. It is set wherever the cache is filled from the
  runtime: at entry (`qore_rt_load_local_raw()`, which returns a reference itself, and
  `qore_rt_value_is_reference()`; fast-entry parameters from the argument bits), on a stale
  reload (`qore_rt_reload_local_if_stale_raw()`, which returns the flag), and by a store.
  `LoadLocal` with the flag set reads the referenced lvalue (`qore_rt_read_reference_local()`);
  the branch is weighted as unlikely. A store to a runtime-stack local with the flag set
  reloads the cache and advances the reload epoch, so a write through the reference is seen
  by every other local; an AOT body local assigned a value as it is keeps the stored value
  in its cache unless the store wrote through a reference. A store to a reference slot local
  with the flag set writes through and advances the epoch; otherwise the cache takes the
  value and the flag is set from it (only a node is checked). `UninstantiateLocal` clears a
  reference slot local's flag with its cache. The flag is loop invariant in a loop that does
  not store the local, so LLVM's loop unswitching can hoist the test; with the default cost
  threshold (50) a loop with debugger step blocks is usually too large, and the read then
  costs one compare and branch on a register.

Code that only inspects an lvalue must not read it through `getValue()`, which
creates a new heap node for a large int stored natively;
`LValueHelper::getInternalNode()` returns the stored node without creating one.
`IRFusedIntLocalOwnership.qtest` checks values across the immediate boundary and
checks that repeated updates leave no heap int behind in every tier and in AOT.
Both this test and `NanBoxDoubleTagCollision.qtest` count the heap nodes
themselves: debug builds count the live `QoreBigIntNode` and `QoreBigFloatNode`
objects (`dbg_get_live_bigint_count()`, `dbg_get_live_bigfloat_count()`), and a
promoted call must leave the counts unchanged.  The leak checks need library
debugging and are skipped without it; the value checks always run.  A negative
control retains 200,000 boxed doubles and verifies that the float count rises by
exactly that many.

The checks used to compare the resident set size (`/proc/self/smaps_rollup`)
with a 2 MiB limit.  That is not a measure of leaked nodes: where transparent
huge pages back the heap, the first touch of one new page makes a whole 2 MiB
page resident, so a leak-free run that touched 4 kB of new memory reported
2052 kB (CI pipeline 62463, job 218748, arm64; job 206719 of pipeline 58541
reported exactly 2048 kB).  The resident set size also depends on the page size,
the allocator and what other threads allocate.

## Large Function Bodies and Cleanup Scaling

Every per-statement exception and thread-exit check in a function branches to
one shared `error_return` block, and that block releases each IR-only local that
owns its value in its own alloca. Emitting one `load` / `store NOTHING` /
`qore_rt_decref` triple per local there is correct but does not scale: SROA
promotes those slots to SSA, so each local then needs a PHI in `error_return`
for *every* edge reaching it. The PHI count is therefore
`IR-only locals x exit edges`, PHI elimination expands each PHI operand into a
machine `COPY`, and LLVM's register coalescer and allocator go superlinear on
the result. A 150-statement body produced 151 PHIs across 751 predecessors —
113k PHI operands and 235k `COPY`s — and took over ten seconds to code-generate;
at 400 statements it did not finish in two minutes. The same body lowered
without the LLVM optimizer, where the slots stay in memory, code-generated in
0.7 seconds, which is what identifies the cleanup shape rather than the function
size as the cause.

This is the same shape clang avoids in its own EH cleanups: clang keeps cleanup
state addressed through memory (`cleanup.dest.slot`, destructor objects
referenced by their alloca address) and emits each cleanup once, so no
cleanup-referenced value ever becomes a promoted SSA value needing a PHI per
exit. Qore now does the same thing where it matters.

`QoreIRToLLVM::prepareBoxedExitCleanupArray()` measures both factors at function
finalization — the number of boxed exit-cleanup slots and the predecessor count
of `error_return_block` — and, only when their product exceeds
`getExitPhiBudget()`, records
the slots in a table of the cleanup frame and replaces the whole triple
sequence with a single `qore_rt_cleanup_run_frame()` call. Keeping the slots in
the frame keeps them in memory, so no PHI is needed and code generation stays
linear. The slot set is everything `emitPreinstantiatedCleanup()` releases, in
emission order: pre-instantiated entry cleanup slots, fast-entry parameter
slots, then the IR-only locals that own their value directly — covering only one
of the three leaves the other two to rebuild the same web. Every function below
the budget keeps the inline triples and full SSA promotion of its slots.

`getExitPhiBudget()` is `getCleanupPhiBudget()` (`QORE_JIT_CLEANUP_PHI_BUDGET`,
default 4096) in AOT code and wherever the variable is set, and 192 in the JIT
(qore#8186). In the JIT the PHIs dominate the compile time long before 4096:
the jitcost probe of qore#8142 with 48 statements has 8 locals and 122
exit edges, and with the inline form its compile grew with the square of its
size (78M host instructions per statement at level 3 between 48 and 96
statements, 14M with the table). The hot functions of the perf rows have at
most 168 operands (`run_tc()` of the tc row: 8 locals and 21 edges) and keep the
inline form. `prepareIteratorCleanupArray()` uses the same budget. The
temporaries have a rule of the same shape of their own, below (qore#8350).

**The size reference mode.** The JIT's size budget (`QORE_JIT_MAX_LLVM_INSTRUCTIONS`,
`jit_check_llvm_budget()` and `jit_check_llvm_function_budget()` in `QoreJIT.cpp`) is
measured on the code that the lowering makes without the reductions of the size of
the code, so that a reduction makes the functions that compile natively cheaper
without making more functions compile natively (a function of 1600 top-level
statements that stayed on the IR tier compiled in 17 s with the reductions above,
#8143). `qore_jit_budget_module()` is the one place that takes that size, exactly,
from the reductions that the lowerings of the compile recorded
(`QoreIRToLLVM::getSizeReductions()`, which includes those of nested lowerings):
- none: the lowered module (of a function, a split function or a batch) is the code
  of the size reference mode, and is checked as it is;
- only step events of a debugger, which make the code smaller by a number of
  instructions in bounds that they record (the four instructions of the test of the
  sink and the store of the frame's statement, and the store of the event location
  unless `removeRedundantRuntimeLocationStores()` removes it), in a function that is
  not split: the lowered module is checked if it is over the budget, or if it is
  within the budget with the most instructions that they save;
- otherwise (the release of locals or iterators with the cleanup table, whose saving
  has no bound, a split function, a batch whose owning fast entries copy reduced
  bodies or whose borrowed templates are removed after the lowerings recorded their
  reductions (`SizeReductions::body_changes`; `materializeOwnedFastEntries()` copies a
  fast entry with its step events), or a size in the bounds around the budget), the
  code is lowered again with `QoreIRToLLVM::setSizeReferenceMode()` into a module and
  a context of their own, which the budget is checked on and which are then
  destroyed; a failure or an exception of that lowering keeps the function on the IR
  tier. A debug build asserts that a reference lowering of step events alone is in
  their bounds.

`QORE_JIT_TIMING` reports the second lowering as a size reference lowering (for a
split function, the sizes of the largest function and of the modules). **Every
lowering that reduces the size of the code that the JIT generates must emit the form
it replaces in the size reference mode and record the reduction in its
`SizeReductions`, with bounds of the instructions that it saves where it has them**:
`emitDebugStepHook()` emits the inline step event and records its bounds, and
`prepareBoxedExitCleanupArray()` and `prepareIteratorCleanupArray()` record a table
that the size reference mode would not take (`getExitPhiBudget()` is
`getCleanupPhiBudget()` there); nested lowerings inherit the mode
(`lowerNestedFunction()`). The budget bounds what LLVM's own per-pass limits do
not: those limits, and the passes that have none (SROA), are listed in
[`jit-compile-cost-budget.md`](jit-compile-cost-budget.md#llvms-per-pass-limits).

`prepareIteratorCleanupArray()` applies the identical treatment to
`iterator_cleanup_allocas` and `qore_rt_iterator_cleanup_frame()`. Iterator
cleanup is written both in the shared error-return block and, by
`emitLateExitCleanup()`, at every `ret`/`resume`, so its multiplier is the same
edge count.

The release of the statement temporaries at the exits (`emitExitStatementCleanup()`
and `emitInvokeCleanup()`) is emitted as a `qore_rt_cleanup_run_frame()` call
at every exit of a function whose cleanup tables are active, which bounds the
code of a function with many exits (qore#5989). The call reads every entry of
its table, about 8 instructions for an empty slot, also at a return taken
before any temporary holds a value. Once the function is lowered,
`QoreIRToLLVM::inlineExitCleanupCalls()` decides the form of the calls.

Replacing them with the inline sequence of their emitter (qore#7905) makes the
slots SSA values merged at every exit, with a call site for each release: the
register allocation of those makes the JIT compile time of a function grow with
exits x temporaries (2.3x per statement for a 48-statement function with 32
temporaries, qore#8197), while the call costs the hot path of a small function
(+15 to +78 Ir per row iteration with the calls at every exit, qore#8350).

**The temporaries' rule (qore#8350)** has the shape of the boxed exit-cleanup
rule above (`prepareBoxedExitCleanupArray()`): a budget of the product, decided
at finalization where the counts are known, with a split form instead of a step.
The three rules side by side:

| Rule | Releases | Decided by | Default | Over the budget |
|---|---|---|---|---|
| boxed exit cleanup (`prepareBoxedExitCleanupArray()`, qore#8186) | entry, parameter and IR-only local slots at the error return | slots x predecessors of `error_return_block` (`getExitPhiBudget()`) | 192 in the JIT, 4096 in AOT code | all the slots in a table, one call |
| temporaries at the exits (`inlineExitCleanupCalls()`, qore#8350) | statement temporaries at each exit | inline releases over all exits (`getExitCleanupInlineCap()`) | 256 | the oldest temporaries inline, the newer ones with a call per exit |
| temporaries of the sequences (`emitTempReleaseSequence()`, qore#8350) | statement temporaries at statement ends and exception or error-return edges | registration index of each temporary (`getTempReleaseInlineTemps()`) | 32 | temporaries from that index with a call for each run of them |

The temporaries registered first are released inline at
every exit, up to `getExitCleanupInlineCap()` inline releases over all the exits
(`QORE_JIT_EXIT_CLEANUP_INLINE_CAP`, 256 by default; 0 gates every call), and
the calls release the others, with tables of their own
(`exit_cleanup_subtables`); the inline releases of an exit follow its call, as
the call releases the newer temporaries, so the order is that of the inline
sequence over all of them (LIFO). The split is by registration order and the
same at every exit, so that a slot is either released inline everywhere, and
stays an SSA value, or by the calls, which make it a slot of the cleanup frame.
A temporary or an exit more adds an inline release up to the cap and a table
entry after it: the code size and compile time grow with temporaries and exits
without a step (before, a function went from the inline form to the calls at 32
temporaries, and the inline form below the step was the larger one: int-sub-dbg
1877 LLVM instructions at 31 temporaries, 1614 at 33). A function within the
cap has exactly the code of the inline form (the hot functions of the perf rows
have at most 108 releases: 12 temporaries x 9 exits); a function over it keeps
the inline releases of the cap and its compile cost stays bounded by it, at the
price of a call for the newer temporaries at each exit, and functions of 32 or
more temporaries within the cap are now inline.

**The PHI operands of the inline releases (Refs qore#8143).** A temporary
released inline at an exit is an SSA value merged there with one PHI operand
for each edge into the exit: the predecessors of the first block with other
than one predecessor on the way back from the block of the call
(`exit_cleanup_merge_block()`), once at an exit where several calls release it
(the first release empties the slot). The exit of a function is reached from each of its
calls that can raise an exception, so a function with deeply nested calls has
thousands of such edges: the 450 nested closure calls of
`qore/stack/CallStackGuard-3.qtest` had 2248 edges into their exit, and the 32
temporaries that the cap released inline made 32 PHIs of 2247 operands each
after `opt -O3` (73703 PHI operands in all), whose PHI elimination and register allocation (60% of `llc`)
made its native compilation 2.6 times as long as with the calls (2.88 s against
1.11 s for `opt` and `llc`, growing 2.8 times per doubling of the nesting).
So the split is also before the first temporary (in registration order) whose
inline releases, each weighted with the edges into the exit of its call, make
the PHI operands exceed `getExitCleanupPhiInputBudget()`
(`QORE_JIT_EXIT_CLEANUP_PHI_INPUTS`, 16384 by default; 0: no limit): about
0.4 s of compile time on the CW host at 27 us per operand, above the most of
the perf rows (2480) and of the large functions of the JIT tests, whose form
it leaves as it was. The size
reference mode, whose code the JIT's size budget is measured on, does not
apply it, and the lowering records the reduction (`SizeReductions::table_exits`),
so that the JIT's budget is checked on the inline form. `QORE_IR_OPT_STATS`
prints the most edges into an exit (`fan-in`), the budget, the temporaries that
it left to the calls (`cut`) and the PHI operands of the inline releases
(`phi-inputs`) on a `temp-exit-phi` line; `ir/ExitCleanupPhiInputs.qtest`
checks them. The lines of a lowering in the size reference mode have the prefix
`IR-OPT-LLVM-REFERENCE:` in the place of `IR-OPT-LLVM:` (see
[the size the cost is measured on](jit-compile-cost-budget.md#the-size-the-cost-is-measured-on)).

The release sequences of the statements and of the exception edges
(`emitTempReleaseSequence()`, and the ordered error-return edges of
`finalizeOrderedErrorReturnEdges()`, whose shared releases (qore#7174) stay
shared) follow the same principle with a split of their own: the first
`getTempReleaseInlineTemps()` temporaries of the function in registration order
(`QORE_JIT_TEMP_RELEASE_INLINE_TEMPS`, 32 by default; 0 releases every
temporary with a table) are released inline by every sequence,
and the others with one `qore_rt_cleanup_release_frame_slots()` call for each
run of them in a sequence, with a table of their entries of its own (before, a
sequence of 16 or more temporaries was released with a call). A table makes the
slots of its temporaries slots of the cleanup frame, a cost of the hot path (+34
to +434 Ir per row iteration with the calls for every sequence), so the number
covers the temporaries of the hot functions of the perf rows; as the tables are
the calls' own, a sequence's table no longer makes every temporary of the
function a slot of the frame, nor keeps the calls at the exits (`other-reads`).
The exits release no temporary inline that the sequences release with a table
(their split is at most this number), so the temporaries of a function released
inline form one set: those registered before one split, which stay SSA values,
while the others are slots of the frame (asserted in a debug build). A temporary
more adds an inline release or a table entry to the sequences that release it.
At the exits, the newest temporary is above the split once the cap is reached,
so it adds a table entry (and a call at the exits that had none) and leaves the
split as it is; an exit more, or a temporary registered before others, can lower
the split, which replaces the inline releases of the temporaries above it with
entries of the calls' tables at each exit: then the instructions can drop by a
few (about 2 for each inline release, against about 7 for each call added), and
the compile cost, which grows with the inline releases, stays bounded by the cap
(ir/TempReleaseSplit.qtest checks the sizes around 16 and 32 temporaries).

The inline releases of the sequences are repeated in each sequence that
releases the first temporaries, so a function with thousands of statements that
hold temporaries (the 2700 of `big()` in qore/threads/FrameCheckStack-1.qtest)
had about 2600 of them, and went over the JIT's compile budget
(`QoreJIT::getMaxJITLLVMInstructions()`, 52000 at opt level 3 at the time) that its table
form was within (qore#8411). They are bounded per function by
`getTempCodeBudget()` (`QORE_JIT_TEMP_CODE_BUDGET`, 256 by default; 0: no
limit): the release sequences count their inline releases that tables could
make instead (`temp_release_budget_releases`, of the temporaries with an entry
in the table: `hasTempReleaseTableEntry()`; a release that the ordered
error-return edges share counts once), and the first sequence that would take
them over it (`checkTempReleaseInlineBudget()`) sets the function's split
(`temp_release_inline_temps`) to 0, so that
it and the later sequences release every eligible temporary (one that has a
table entry) with the tables, and the exits release none of them inline (their
split follows it). The releases of the temporaries without an entry stay inline
and do not count; once the table has overflowed (a slot that cannot be a slot of
the frame, or more slots than the rough capacity estimate) none has one, a
defensive path that no test exercises.
The temporaries that the earlier sequences released inline are slots of the
cleanup frame then, which their inline releases read. The same budget, a second
bound of the one knob, bounds the stores of the `temps_held` flag of the gated exit calls (below), which grow with
the statements that hold temporaries too: over it, the calls are not guarded
with the flag. A function without a cleanup frame has no tables and releases its
temporaries inline whatever the budget. The functions of the perf rows have at
most 203 inline releases in their sequences (the top-level code of
bench-hasheq.q; 23 in a function), within the budget (ir/TempCodeBudget.qtest).

Both budgets are the same in every mode (JIT, the size reference mode and AOT),
so they record no size reduction (`SizeReductions`). `QoreIRToLLVM.cpp` is in
the qcc format fingerprint, so the AOT modules are rebuilt with the new form.

The calls that stay, and all the calls of a function that keeps them for their
releases (`kept=gated`, `budget` and `big-fn`), are gated:
`QoreIRToLLVM::gateExitCleanupCalls()` decides each one from a forward data
flow over the CFG of whether each slot of the two tables may hold a value (on
some path) and must (on every path): a store of a constant NOTHING into a slot
empties it, and any other instruction that uses its address can put a value in
it (a store of anything else, a call given it, a store of the address, as for
the arguments a call consumes: anything written through the address is written
after that instruction). The flow visits the blocks in a reverse post order
built with `qoreForEachSuccessor()`, as LLVM's graph traversals require a
terminator in every block. Then for each call:

- no slot of its run may hold a value: the call is removed (the early return of
  a function, ex: `AbstractHttpRequestHandler::authenticateRequest()` on its hot
  path);
- one must: the call stays;
- otherwise: the call runs only if an i8 flag `temps_held`, cleared at the entry
  and set before each instruction that can put a value in a slot (a store each
  time such an instruction runs, also in a loop), is set (not when the added
  blocks would reach qcc's `--big-fn-threshold`);
- a call that stays reads only the entries of its run whose slots may hold a
  value there, in their order, from a table of its own
  (`exit_cleanup_subtables`, made by `finalizeCleanupFrame()`).

The calls stay for all their releases (`kept=<reason>`), gated unless another
reader of the tables, an initializer or `optnone` keeps them as they are, when:

- the cap is 0 (`gated`);
- other code reads `invoke_cleanup_table` or `exit_temp_cleanup_table`
  (`other-reads`: a `qore_rt_cleanup_release_frame_slots()` call of a release
  sequence over its budget);
- the inline releases exceed `getCleanupPhiBudget()` (`budget`; 0: no limit);
- the function is an initializer (`__const_init::` and the others), which runs
  once (`init`);
- the function is not optimized (`optnone`), or the added blocks would make it
  reach qcc's `--big-fn-threshold` (`big-fn`, `getBigFunctionThreshold()`).

`QORE_IR_OPT_STATS` prints the choice for each function (`temp-exit-cleanup ...
table=<0|1> gated=<0|1> removed=<n> flagged=<n> narrowed=<n> frame-writes=<n>
inline=<n> split=<n> seq-inline=<n> seq-table=<n> kept=<reason>
gate-fail=<reason>`: `inline` is the releases put in the place of the calls,
`split` the number of temporaries released inline, `seq-inline` and `seq-table`
the releases of the release sequences, inline and by tables), and the debug-only
`dbg_get_cleanup_run_frame_count()` counts the calls of the helper in the thread
(ir/CleanupFrameTableBudget.qtest, ir/TempReleaseSplit.qtest).

A third instance of the pattern lives on the temp-boundary path.
`flushLocalReloadStateAtTempBoundary()` emitted a two-block NOTHING test per
tracked local at *every* temp boundary, so a function paid
`tracked locals x temp boundaries` basic blocks: the reflection test's
1621-line `namedCallReflectionTests()` reached 88062 rotations — 95% of its
184933 basic blocks and 74% of its instructions, before the optimizer ran at
all — and could not be code-generated in half an hour. At or above
`getReloadChainCallThreshold()` (`QORE_JIT_RELOAD_CHAIN_CALL_THRESHOLD`, default
32 trackers and deferred slots together) the same tests, rotations and
valid-epoch stores run inside `qore_rt_reload_chain_flush()`: one call per
boundary, with a constant table of the slots in the order of the inline form
(pairs of tracker and deferred slot, then the valid epochs), which are the first
slots of the cleanup frame (qore#6299). A call per tracked local, as the first
helper form made, still left the code of a function growing with
`tracked locals x temp boundaries`. Smaller functions keep the inline form so LLVM
can fold it away. A cancelled finalization of the slot table (or of the handler
local table, qore#6305) refuses the function: its lowering fails, and it stays on
its previous tier.

Together these took that method from an unbounded hang to 29s.

**The cleanup frame.** Every helper above reads a table of stack slots: the
invoke and exit temporaries, the boxed exit cleanup, the iterators, the reload
chains and the records of the table-driven handler code (`qore_rt_obe_*()`).
The tables were arrays of the addresses of the slots, written in the entry block
of the function: a function with 100 catch blocks that have a handler stored
about 3400 addresses there, in one region without a call, and LLVM's machine
scheduler (`ScheduleDAGInstrs::addChainDependencies()`), its spill weights and
its register allocator took time in more than the size of the function for it
(qore#6299). Each alloca that a table covers is now a slot of one array, the
cleanup frame (`QoreIRToLLVM::cleanup_frame`), and the tables are constant
arrays that give the slots by their indexes (`QORE_FRAME_ENTRY_SHIFT`, with the
tags of the exit release; `QoreObeLocal` records with the indexes of the
storage of a local): the helpers take the frame as an argument. The calls
reference a placeholder global while the function is lowered, as the slots of
the invoke and exit tables are registered with the code;
`finalizeCleanupFrame()`, once all of the function is emitted, gives the slots
their indexes (the reload chain slots first, at the indexes of the flush
tables), makes the tables, replaces each alloca with a constant GEP of the frame
and clears the frame with one memset, which replaces the stores that cleared
each alloca in the entry block. The GEPs stay in the entry block through the
optimization passes, and a GEP used in another block would be a virtual register
live from the entry block to its last use (an alloca is a frame index in every
block): thousands of them made machine sinking (`MachineSinking`, 17G of the 78G
of a function with 200 catch blocks) and register allocation superlinear. So
`QoreIRToLLVM::sinkFrameSlotAddresses()`, after the optimization passes (JIT and
AOT, beside `expandFloatToIntForTarget()`), gives each block that uses such a GEP
a copy of its own, which folds into a frame index and offset there; it applies
to the static allocas with at least 16 such GEPs, which leaves ordinary functions
as they are (a large function with a few dozen slots had the superlinear cost as
well: qore#8233). A slot that is not an alloca of the entry block
of at most 8 bytes keeps the inline form (the invoke and exit tables stop at
it), and a finalization that finds one anyway refuses the function. Only the
allocas of the tables that are read move, so every ordinary function, which
uses no table, keeps its allocas and their promotion.

**The frame is made after the optimizer (qore#8380).** As an alloca, the frame had
a user for each slot address, the memset and each helper call given it (about
5,600 in a function of 800 statements), and SROA, which has no limit on the uses
that it walks, walked all of them on each of its runs before giving up on the
escaping alloca. So `finalizeCleanupFrame()` makes the frame with a call of
`qore.frame.new(i64 <slots>)` (`getCleanupFrameFunction()`: `nounwind willreturn
memory(inaccessiblemem: readwrite)`; the call's result is `nonnull align 8
dereferenceable(8 * slots)`, not `noalias`), and the slots stay constant GEPs of
its result, so that alias analysis still tells the slots apart (store forwarding
and dead-store elimination between slots work as before).
`QoreIRToLLVM::lowerCleanupFrames()` makes each call an alloca after the
optimization passes, before `sinkFrameSlotAddresses()` (the two JIT compile paths,
`optimizeModule()`'s callers in `QoreJIT.cpp`, and `emitObjectFile()` of qcc), at
every optimization level: in the call's place in the entry block, after the
allocas that the inliner moved there, so the stack frame has the layout of the
alloca. The frame of an inlined callee would be a call in the body of its caller,
which would become an alloca at the start of the entry block without the lifetime
markers that the inliner gives the allocas that it moves (lifetime markers are
only for allocas, and LLVM 22 rejects others), so that several inlined frames
would take the sum of their sizes on the stack, not the largest. Nothing in the
code forbids inlining a function that has a frame (the fast entries of batch
callees are `inlinehint`), but none is inlined: the frame is only made for a
function whose cleanup goes through the runtime's tables (more than
`DefaultExitCleanupInlineCap` releases at its exits, handler, iterator or
reload-chain tables), and LLVM's cost of inlining even the smallest generated
function is far above its threshold (325 for `inlinehint` at O3): 1400 for a fast
entry that returns `("t" + n).size()`, which has no frame, and 1885 for one that
returns the sum of the sizes of two such strings with a frame of 6 slots
(`QORE_JIT_EXIT_CLEANUP_INLINE_CAP=0`; LLVM's inline remarks on the module of qcc
with its allocas moved to the entry block, as in the JIT); a fast entry of qcc
with a debugger entry (`emitAOTDebugFastEntry()`) has an alloca outside its entry
block, which LLVM never inlines. The frames made and lowered (the `cleanup-frame`
and `cleanup-frame-lowered` lines of `QORE_IR_OPT_STATS`) are in the same
functions for the cgrows bench scripts in the JIT and with qcc -O3 and for the
Util, Mime, FsUtil and HttpServerUtil modules with qcc -O3 (234 frames), and in
small programs whose every function has a frame
(`QORE_JIT_EXIT_CLEANUP_INLINE_CAP=0`). The declaration is `nomerge`, so that
SimplifyCFG never sinks two calls into one whose size is a phi; a call whose size
is not a constant fails an assertion and, in a release build, the function is
refused. TailCallElim marks a call `tail` only if it cannot reach an alloca of its
caller, and it does not see the call as one, so it marks the memset of the frame
and could mark the calls given the frame or made after it escapes; the lowering
clears those markers with the walk of TailCallElim (`AllocaDerivedValueTracker`)
on the new alloca, so a sibling call never runs after the stack frame that holds
the slots is released. The optimized code differs from that of the alloca only in
accesses to the frame: dead-store elimination drops a store that the caller cannot
see after a return or an unwind only into an alloca, and GVN and EarlyCSE forward
the zeros of the memset across calls only into an alloca that has not escaped yet,
so with the intrinsic some `store i64 0` to slots before an exit stay, the slots
that the stack-overflow path releases are loaded and released although they still
hold the zeros of the memset, and the memset is not shortened to the slots that
are read (`noalias` on the call does not change this). The machine code of the
bench loops of the #8317 rows is identical apart from the large top-level code of
`q` and `o`; `ir/JITCleanupFrameIntrinsic.qtest` checks that the optimized IR of
the JIT and of qcc with and without the intrinsic differs only in frame accesses.
A module that still declares `qore.frame.new` at code generation (a call would be
an unresolved symbol) is refused (`checkCleanupFramesLowered()`, before
`addIRModule()` and in `codegenModuleToObjectOnce()`): the JIT keeps the function
on the IR tier and qcc fails. `QORE_JIT_DISABLE_FRAME_INTRINSIC` makes the alloca
at once in the JIT and in qcc, for diagnosis only. `QORE_IR_OPT_STATS` prints
`cleanup-frame ... frame=intrinsic|alloca` at the finalization and
`cleanup-frame-lowered function=... slots=... untailed=...` for each lowered
frame. The compile cost and the LLVM limits that matter here are in
[`jit-compile-cost-budget.md`](jit-compile-cost-budget.md#the-cleanup-frame).

**The slots that a large merged exit reads are in the frame (qore#8382).** Every
exception check of a function branches to its merged exit: the error return
(`error_return_block`), with the exception exit (`exception_exit_tail`), the
shared return (`return_tail`) and the common cleanup of the landing pads
(`function_common_cleanup`), which SimplifyCFG merges further. That exit releases
the temporaries that the exits release inline (the first
`getTempReleaseInlineTemps()` registered, `inlineExitCleanupCalls()`), the
boxed-local cleanup values (`box_cleanup`, `trackBoxedTempCleanup()`) and the
locals released inline. As allocas, SROA promotes them, and the value of each at
the merged exit becomes a PHI with an incoming value for each of its edges, nearly
all the constant 0: 2063 to 8063 PHI incoming values (one per predecessor of the
optimized exit) in the rtstack functions of 200 to 800 statements, 999 to 3999
in the calls functions. On x86-64, PHI elimination puts a copy of the constant in each
predecessor, and the register coalescer rematerializes each and then walks every
def and use of the PHI's register (`reMaterializeTrivialDef()` ->
`updateRegDefsUses()`, LLVM 21), which is quadratic: up to 45% of llc. So when
the heads of the merged exit have more than `getExitFrameSlotEdges()` predecessor
edges in all (`DefaultExitFrameSlotEdges`, 256; `QORE_JIT_EXIT_FRAME_SLOT_EDGES`,
0 turns it off), `finalizeExitFrameSlots()` makes every alloca that a block
reachable from those heads loads a slot of the cleanup frame (an alloca of the
entry block of at most 8 bytes, `isCleanupFrameSlotCandidate()`), as the
table-released temporaries are: the optimizer does not promote frame slots, so
no PHI with an incoming value per edge forms, and the loads, stores and inline
releases stay as they are, through constant GEPs of the frame. It runs after the
slot simplification (`simplifyLocalSlots()`), whose work on these allocas it
keeps, from the one site of every mode (JIT, the size reference mode and qcc), so
the rule and the threshold are the same in all of them (the JIT and qcc lower the
same function differently, so they count different edges, ex: 365 in the JIT and
243 in qcc for the calls function of 60 statements, and the move can happen in one
and not the other); it removes the lifetime markers of the
allocas that it moves, adds their slots after the others (the frame is resized,
or made for them if the function had none) and drops their stores of zero before
anything else uses them, as `finalizeCleanupFrame()` does. A function under the
threshold is unchanged. Each moved slot keeps its loads and stores in memory on
the hot path, as the table-released temporaries do, which only functions with
such a large exit pay; qcc's functions of 200 blocks or more are `optnone` and
promote nothing, so for them the change only moves allocas. `QORE_IR_OPT_STATS`
ends the `cleanup-frame` line with `exit-edges=<E> exit-slots=<K>`, and the line
counts the moved slots and their uses with the others;
`ir/JITCleanupFrameExitSlots.qtest` checks the threshold and that the final
module of a function above it has no PHI over it, and
`ir/JITCleanupFrameExitSlotsUnwind.qtest` the exits of such a function in every
mode and with qcc. The measurements are in
[`jit-compile-cost-budget.md`](jit-compile-cost-budget.md#the-merged-exit).

Two details matter for correctness. The runtime helper releases slots in LIFO
order, so the slots are recorded in order and the values are released in
exactly the order the inline sequence used; destruction order of locals is
observable through destructors. And the choice is made before any cleanup is
written, so the shared error-return block and the shared EH common-cleanup block
agree on which form they emit.

The IR-side dataflow analyses that feed this path (`qore_ir_mark_local_list_pushes()`
and `qore_ir_mark_in_place_string_appends()`) use `QoreIRLocalBitSet`, a dense
bit vector, as their lattice element. A hash set copies one node per element on
every block merge and transfer, which costs `O(blocks x candidate locals)`
allocations and was the largest remaining cost of lowering a very large body.

## Call site placement (2026-12-05)

Native code sets the thread's call site (#5564) only for the calls that take it
(`QoreIRToLLVM::placeCallSite()`): the store that `emitCallSiteSet()` emits before a
call instruction is moved, once the instruction is lowered, before each call of the
instruction's blocks that can make the callee's frame from the call site, and the call
site is cleared after it (at the normal destination of an invoke). A call that takes no
call site (`callTakesNoCallSite()`) is an intrinsic, the native fast entry of a function
(the call of a method's fast entry keeps it), a frame push that is given the call's
location (the AOT frames, and the JIT's `qore_rt_push_native_call_frame_at()`), or one of
a few runtime helpers that make no frame (guards, the callee's context, argument and
result conversions, boxing, releases). So a loop that calls a function through its native
fast entry sets no call site, while the ordinary call of a fallback or of a debugger
detour and a native attempt that can decline still find it. A frame given its location
clears a call site only if one is set (`push_native_call_stack_location()`).
`QORE_DISABLE_CALL_SITE_PLACEMENT` (read when the code is compiled) keeps the store before
the instruction and the clears after it. `CallSitePlacement.qtest` checks the frames'
locations in every mode and in AOT code, and that the loop body of AOT code sets no call
site.
