# Standard entries that call their fast entries (qore#8304)

Copyright (C) 2026 Qore Technologies, s.r.o.

A function with a native fast entry has one body: its standard entry (the runtime ABI, whose arguments the runtime
binds in runtime variables and whose result is boxed) binds the arguments and calls the fast entry, which has the
function's code.  Before qore#8304 both entries were lowered with the whole body, so each such function was compiled
twice.  `QoreIRToLLVM::emitStandardEntryWrapper()` emits the standard entry; `lowerFunctionIntern()` emits it in place
of the body once the analyses of the function (the facts that the runtime reads, its debug subprogram) are done.

Why there were two bodies: the fast entries were lowered with a lowerer of their own beside the standard entry's body
from their introduction (the AOT functions' fast entries in the change of PR #5331, `272625c428c`, with
`setFastEntryMode()`, which lowered the JIT batch callees' fast entries the same way; then the AOT batch callees and
static methods, `275ae89b3b7` and `1bef5b7851d`), and no change made the standard entry call its fast entry before
qore#8304: no commit of the history has such a standard entry (searched in the commit messages and with `git log -S` on
the code, including the commits that PR #5331 squashed).  It was neither a regression nor a path that an earlier change
missed: the wrapper had not been implemented.

## Where

- AOT functions and methods (`lib/QoreAOT.cpp`; a method's standard entry also publishes the method's native entry,
  `emitNativeMethodBinding()`), and AOT closures with a direct fast entry (`<symbol>_direct_fast`), whose captures
  the standard entry passes after the parameters.
- JIT batch callees whose standard and fast entries the same batch lowers (`lib/QoreJIT.cpp`), except those with
  a captured scalar targeted by `remove` or `delete`. A sibling closure can clear it before entry. The native
  capture argument cannot represent `NOTHING`, so the standard entry keeps its own body.
- Not: outlined functions, generic specializations (a fast entry of another IR), code built with debugger checks or
  `preserve_debug_calls`, and every function that `qore_ir_standard_entry_can_wrap_fast_entry()` refuses:
  - a parameter that takes its argument over (`design/param-take-over.md`): a write to it must release a temporary
    argument at the write, which a wrapper would delay to the return;
  - a frame that can be read by name (`QoreIRFunction::reflective_frame`, `PO_ALLOW_DEBUGGER`) or that needs a call
    frame, a function that can deoptimize, one that reads `argv` (only the standard entry receives the arguments after
    the parameters), and a variant with no signature;
  - every function when `QORE_DISABLE_STANDARD_ENTRY_WRAPPER` is set (the code before qore#8304).

## Arguments and result

- A boxed parameter is moved out of the runtime variable that the runtime bound (`qore_rt_take_param()`), so that
  the call holds the argument once, as a direct call of the fast entry does.  A parameter whose native cache can hold
  a reference (`usesReferenceFlag()`, from the same store facts as the fast entry's body,
  `recordWeakOrElementStore()`) keeps a reference in its variable and has any other value moved
  (`qore_rt_take_param_raw()`; AOT code calls it through a function that references it weakly, see
  `design/module-api-version.md`).
- The value taken for a parameter that can hold an object and whose base type is not `object` is marked with a
  real reference (`qore_rt_object_param_mark()`, released with `qore_rt_object_slot_release()`), as the runtime
  variable marked it; the fast entry marks the object of a parameter whose base type is `object` (`object`,
  `*object`, a class) itself.  So the object has the real references that it has in a call of a standard entry
  with a body, which defer the scans of its recursive set (`design/dgc.md`).
- Native parameters and captures are loaded (`qore_rt_load_local()`) and converted to the fast entry's ABI.
- The value of a native argument (an int, a float or a bool, which has no destructor) is released once it is
  converted, before the call.  The boxed arguments, which the fast entry borrows, are released after the call; the
  fast entry is check-based (no C++ exception leaves it), so these releases are the only ones, and they are made in
  the reverse order of the parameters, as the standard entry's body released its locals, so that the destructors of
  temporary arguments run in the order of the AST interpreter.  With an exception pending (the destructor of a local
  or an on_exit handler raised one after a return), a boxed value of the call is released before them, and the
  wrapper returns NOTHING, as the AST interpreter releases the value of a return that an exception follows before the
  parameters (#6039, #9689); the test of the exception is inline (`emitPendingExceptionTest()`), and the release is
  in a cold block.
- A self-recursive call that the fast entry makes through the runtime (`qore_rt_call_self_recursive_aot()`) is given
  the standard entry, whose ABI the runtime calls, never the fast entry being lowered.
- A native int result is boxed as `boxValue()` boxes it: inline when every return of the function has an inline int
  range (`QORE_DISABLE_AOT_IMMEDIATE_NUMERIC_FACTS` disables it), with an inline range check in AOT code
  (`QORE_DISABLE_AOT_INLINE_DYNAMIC_INT_BOXING` disables it), with the helper otherwise.

## Stack

A standard entry that calls its fast entry is a native frame of its own on the path of the runtime's calls (calls
through call references, `call_function()` and the other calls by name), where the standard entry with a body was
one, unless the call is a tail call:

- a wrapper with no boxed argument and a boxed result has nothing to do after the call, which it makes as a tail
  call: a guaranteed one (`musttail`) when the two entries take the same arguments (a function with no parameters and
  no captures), and otherwise one that the code generator makes a sibling call (a jump) when the fast entry's
  arguments can be passed in the wrapper's place (in registers on x86-64, where qcc makes the jump at -O0 as well as
  at -O3); the wrapper's frame is then not on the stack while the fast entry runs;
- a wrapper with a boxed argument releases it after the call (the fast entry borrows it), and one with a native
  result boxes it: both keep their frame.

The depth that a recursion through a call reference reached before `STACK-LIMIT-EXCEEDED` (debug build, x86-64,
qcc executables; the separate bodies with `QORE_DISABLE_STANDARD_ENTRY_WRAPPER`; JIT code is the same with and without
the wrapper):

|!function|!-O3 separate bodies|!-O3 wrapper|!-O0 separate bodies|!-O0 wrapper
|`int sub f(int n)`, through `code`|4676|4718|4185|4151
|`auto sub f(int n)`, through `code`|4718|4805|4398|4361
|`auto sub f(auto n)`, through `code`|3932|3844|3414|3348

The fast entries of the first two return boxed values and their parameters are native, so their wrappers jump to the
fast entries at -O0 and at -O3, and the third keeps its frame.  With a tail call the depth is that of the fast entry's
frame alone, which is smaller than the separate standard body's frame at -O3 and a little larger at -O0 in these
functions (measured: the -O0 wrappers jump to their fast entries too).  A wrapper that keeps its frame costs one small
frame per call (48 bytes at -O3 on x86-64, with the return address), about 2% of the depth of such a recursion.
`examples/test/ir/StandardEntryWrapperParamRelease.qtest` checks that the wrappers of the functions with nothing to do
after the call end with a tail call, a guaranteed one where the entries take the same arguments.

## Tests

`examples/test/ir/FastEntrySingleBody.qtest` counts the bodies of the entries; the release order, real references,
references given to untyped parameters, native parameters and the parameters that take their arguments over are
compared with the AST interpreter in every mode and in qcc executables, with and without the wrapper, in
`examples/test/ir/StandardEntryWrapperParamRelease.qtest`, which also checks that the functions it covers have
wrappers.
