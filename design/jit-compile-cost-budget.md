# JIT compile cost budget

The JIT compiles a function (or a split function, or an interprocedural batch) to native code only if its compile
cost is within a budget; otherwise it stays on the IR tier, which runs it with the same semantics. The budget is
checked on the module as it was lowered, before LLVM optimizes it. That is the point where the size is known exactly
and nearly none of the time of the compile has been spent yet (`jit_check_llvm_budget()` in `lib/QoreJIT.cpp`,
qore#7174, qore#8296).

## Cost model

For a function of `I` LLVM instructions as lowered, the CPU time of its optimization and code generation is about
`a*I + b*I^2`. The superlinear part comes from register allocation and from the passes that walk the function's long
chains of calls and blocks. It grows with the size of each function, not with the number of its promotable locals: a
function whose locals live on the runtime stack is as superlinear as one whose locals are allocas.

The cost of a function, in units of LLVM instructions, is `I + I^2/K` with `K = a/b`. The JIT computes it exactly in
integers as `K*I + I^2` (`qore_jit_function_cost()`).

The cost of a module is the **sum** over its defined functions (`qore_jit_module_cost()`):
- the coordinator and the helpers of a split function (`jit_function_split`);
- the members of a batch;
- the one function of an ordinary compile.

A split function costs the sum of its parts, not the cost of its largest part.

`K` depends on the JIT optimization level (`qore_jit_cost_k()`):

|!level|!K|!a (us per instruction)|!b (us per instruction^2)
|0|30101|11.92|3.96e-4
|1|32887|15.98|4.86e-4
|2|34820|15.69|4.51e-4
|3|24636|18.45|7.49e-4

The values were fitted (least squares on the relative error) to the compile CPU time of generated functions of 100 to
1600 statements on a release build:
- straight-line top-level code with many locals;
- assignment chains;
- the same in a sub, with locals on the runtime stack and with native int locals;
- long expressions.

The model's largest error over these functions is 27% at level 3 and 33% at level 0. A model in the number of
promotable allocas times blocks fits much worse (71%), as functions without promotable locals are just as
superlinear.

## The budget

`QoreJIT::getMaxJITLLVMInstructions(opt_level)` is the size of one function that may be compiled. A module is
compiled if its cost is at most that function's cost: `sum(K*I_f + I_f^2) <= K*cap + cap^2`. So a module of one
function compiles up to the cap exactly (`I = cap` compiles, `I = cap + 1` does not). The decision depends only on
instruction counts, so it is the same on every host.

The defaults (`QoreJIT::getDefaultMaxJITLLVMInstructions()`) are the size of one function that compiles in about 3 s
of CPU on a release build:

|!level|!default cap
|0|73000
|1|64000
|2|66000
|3|52000

- **Environment variable:** `QORE_JIT_MAX_LLVM_INSTRUCTIONS` sets the cap for every level. `0` means no limit. An
  invalid or empty value is ignored.
- **No IR budget:** when the variable is not set and `QORE_JIT_MAX_IR_INSTRUCTIONS` is `0`, there is no limit either.
- **Where the level is read:** the optimization level is read in the lowering phase, before the budget module is
  chosen (`getEffectiveJITOptLevel()`), as the budget depends on it.
- **Reported size:** a skipped compile is reported (`QORE_JIT_TIMING`) with the effective size of the module: the
  smallest size of one function whose cost is at least the module's (`qore_jit_effective_size()`). A cap at that size
  compiles the module, and one under it does not.

## The size the cost is measured on

The cost is measured on the code of the size reference mode, the code before the size reductions that the lowering
makes (`qore_jit_budget_module()`, qore#8186). So a reduction makes the functions that compile natively cheaper
without making more functions compile natively.

When the only reductions are the step events of a debugger in an unsplit function, the lowered module decides the
budget without a second lowering if either of these holds:
- its cost is over the limit (the reference code costs more);
- its cost with the most instructions that the step events save, all added to its largest function, is within the
  limit. The cost is convex in a function's size, so that is the worst case.

The slot simplification below records the instructions that it removes exactly, for each function
(`SizeReductions::slot_saved`). They are added to the size of each function before its cost is taken, so they do
not force a second lowering by themselves: with only those reductions, the lowered module with them is the reference;
with step events too, the rules above apply to the module with them. The release of locals with the cleanup table, a
split function with step events, bodies copied or removed after the lowering (`body_changes`), and a recorded function
that is not defined in the module still lower the code again. `QORE_JIT_CHECK_SIZE_REFERENCE` makes the second
lowering for every compile with reductions and, with `QORE_JIT_TIMING`, reports whether each function's reference size
is its lowered size plus its recorded reductions; debug builds assert it whenever the second lowering is made for a
module whose reductions are only those of the slots and step events.

## Slot simplification

`QoreIRToLLVM::simplifyLocalSlots()` runs at the end of the lowering of each JIT function (not in AOT code, not in the
size reference mode), on the scalar allocas of the entry block whose only users are simple loads and stores of their
type and lifetime markers (qore#8317). The lowering stored in them at places the values do not need:
- every slot is cleared in the entry block;
- the cleanup slots of a local are released again at each exit of its scope, after the statements that put values in
  them released them;
- a fresh slot's old value is read and released before its first store;
- a native local is reset at the exit of the function.

Each such store is a definition of the slot. LLVM's promotion of the slots (SROA, mem2reg) walks the dominator subtree
of each defining block to place phis: in long straight-line code, that is the rest of the function, so the optimization
grew with locals x blocks (SROA was about 80% of the level-3 compile of the generated chain, locals and budget
functions).

For each slot, walks over the blocks; the walks of all slots of a function, in both directions, visit at most
`SlotWalkPerBlock` blocks for each block of the function and `SlotWalkBudget` more:
- when the first access of the slot is a store of zero in the entry block, a load that no store of another value
  reaches reads zero: it is replaced with zero, and the `qore_rt_decref()`/`qore_rt_decref_nothrow()` calls given its
  value are removed;
- a store from which no load is reachable before another store of the slot is removed.

A slot whose walk exceeds the budget keeps the loads, stores and releases that the walk was for. `QORE_JIT_DISABLE_SLOT_SIMPLIFY` turns it
off; `QORE_IR_OPT_STATS` prints a `slot-simplify` line for each function (`ir/JITLocalSlotSimplify.qtest`).

## What the defaults keep on the IR tier

On the perf tests and the JIT tests at level 3, the largest ordinary function lowers to about 41000 instructions, under
every default.

Split modules of many large parts compiled for 13 to 24 s each before the sum rule:
- the generated top-level fixtures of `ir/arith-parse-result-types/` (about 36 parts of 19000 instructions);
- the generated top-level fixtures of `ir/union-comparisons/`.

They now stay on the IR tier by default. Those tests set `QORE_JIT_MAX_LLVM_INSTRUCTIONS` themselves so that they keep
testing native code generation.

## Follow-up

The passes that make the quadratic term are register allocation (`RegAllocBase::allocatePhysRegs`, 22% to 40% of
the compile of 800 to 1600 straight-line statements, growing 6x to 11x per doubling) and, for functions with many
promotable locals, `SROA`, `PromoteMemToReg` and `IDFCalculator` (about 4x per doubling together). A change that
shortens the live ranges of the values that cross the calls of long straight-line code would lower `b` and could raise
the caps: qore#8317.
