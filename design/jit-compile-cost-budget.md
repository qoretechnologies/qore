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

The cost of a module is the **sum** over its defined functions (`qore_jit_sizes_cost()`; the decision is
`qore_jit_budget_check_sizes()`, which the tests check through `dbg_jit_budget_check()`):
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
  smallest size of one function whose cost is at least the module's (`qore_jit_effective_size()`).
  - When it is exact, a budget at that size compiles the module and one under it does not.
  - When the module as lowered, with reductions of its size, already decides the rejection (see below), the reported
    size is that of the reduced code and is marked as a lower bound (`at least N`). The code of the size reference
    mode, which a budget is compared with, is at least that large; a budget at `N` may still keep it on the IR tier.
    The exact size is reported when the code is lowered again in the size reference mode (`size reference lowering`).
  - A cost that no budget admits is reported as `more than 9223372036854775807`.
- **Arithmetic:** the costs are 128-bit integers (`qore_jit_cost_t`). They are exact for every budget and size up to
  `INT64_MAX`, the largest budget accepted, and sums saturate. The inverse is a bounded binary search.

## The size the cost is measured on

The cost is measured on the code of the size reference mode, the code before the size reductions that the lowering
makes (`qore_jit_budget_module()`, qore#8186). So a reduction makes the functions that compile natively cheaper
without making more functions compile natively.

When the only reductions are the step events of a debugger in an unsplit function, the lowered module decides the
budget without a second lowering if either of these holds:
- its cost is over the limit (the reference code costs more);
- its cost with the most instructions that the step events save, all added to its largest function, is within the
  limit. The cost is convex in a function's size, so that is the worst case.

## What the defaults keep on the IR tier

On the perf tests and the JIT tests at level 3, the largest ordinary function lowers to about 41000 instructions, under
every default.

Split modules of many large parts compiled for 13 to 24 s each before the sum rule:
- the generated top-level fixtures of `ir/arith-parse-result-types/` (about 36 parts of 19000 instructions);
- the generated top-level fixtures of `ir/union-comparisons/`.

They now stay on the IR tier by default. Those tests set `QORE_JIT_MAX_LLVM_INSTRUCTIONS` themselves so that they keep
testing native code generation.

## Measurements

All measurements are on release builds, at JIT optimization level 3, on one x86-64 host.

**Runtime of the perf tests** (`run_tests.sh -P`, 9 tests): three alternating rounds with
`QORE_JIT_MAX_LLVM_INSTRUCTIONS=150000` (the previous default) and with the new default, median wall seconds. No
function of these tests changes tier, and the times are within noise (-3.4% to +0.6%):

|!test|!150000|!default
|Http2PerfTest|1.02|1.01
|LoggerPerf|0.41|0.41
|PipelineMemory|0.45|0.45
|RestClientPoolPerf|0.56|0.56
|SsePerfTest|9.34|9.30
|TableMapperPerformance|0.58|0.56
|WebSocketH2PerfTest|4.84|4.87
|WebSocketPerfTest|3.74|3.74
|recursion-frame-budget|0.45|0.44

**Compile instructions of the generated fixtures** (callgrind with `--toggle-collect` on the JIT's compile
functions): compiled natively (before the sum rule) and with the default budget, which keeps their split top-level
functions on the IR tier (the lowering, the size reference lowering, the check and the other compiles of the fixture
remain):

|!fixture|!compiled natively|!default budget
|`ir/arith-parse-result-types/arith-result-cases.q`|228.0e9|37.5e9
|`ir/union-comparisons/union-comparison-cases.q`|144.5e9|19.2e9
|`ir/union-comparisons/or-nothing-comparison-cases.q`|135.9e9|17.9e9

**A split function just under the default budget**:
- the function: the 100-statement fixture of `ir/JITLLVMBudget.qtest`, split into 5 parts with
  `QORE_JIT_SPLIT_TARGET_INSTS=650`;
- its effective size: 51973 LLVM instructions, against the default of 52000;
- its compile: about 1.6 s of CPU (three runs: 1.77, 1.72 and 1.72 s of user time for the whole run, against 0.10 to
  0.13 s with the compile skipped).

The model predicts about 2.9 s, so it is conservative for a module of several smaller functions.

## Follow-up

The passes that make the quadratic term are register allocation (`RegAllocBase::allocatePhysRegs`, 22% to 40% of
the compile of 800 to 1600 straight-line statements, growing 6x to 11x per doubling) and, for functions with many
promotable locals, `SROA`, `PromoteMemToReg` and `IDFCalculator` (about 4x per doubling together). A change that
shortens the live ranges of the values that cross the calls of long straight-line code would lower `b` and could raise
the caps: qore#8317.
