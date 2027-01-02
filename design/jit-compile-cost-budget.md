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
|0|930000|0.88|9.4e-7
|1|51000|7.38|1.44e-4
|2|52000|7.99|1.51e-4
|3|56000|8.26|1.46e-4

The values are those of the fit (least squares on the relative error) of the slowest kind of generated function on the
host that gave the lowest `K` (qore#8626): thread CPU time of the optimization and code generation of functions of 50 to
25600 statements of 6 kinds (straight-line code with many locals, assignment chains, the same in a sub with locals on
the runtime stack and with native int locals, call chains and long expressions), `I` the size that the budget checks,
on release builds of x86-64 (AMD Ryzen 9 9955HX) and aarch64 with the exit frame slot edges at 256
(`QORE_JIT_EXIT_FRAME_SLOT_EDGES`, the default). The slowest-kind fits have errors of 6 to 15% at levels 1 to 3 and 9 to
40% at level 0 (where there is no optimization, only code generation); the fit over all kinds, 38 to 86%, is not used.
The `K` of the slowest kind differs by host (51000 to 650000 at levels 1 to 3); the lowest is used, as it counts the
quadratic part of a module of several functions the most. It matters only for a module of more than one function: the
decision for one function is `I <= cap`.

## The budget

`QoreJIT::getMaxJITLLVMInstructions(opt_level)` is the size of one function that may be compiled. A module is
compiled if its cost is at most that function's cost: `sum(K*I_f + I_f^2) <= K*cap + cap^2`. So a module of one
function compiles up to the cap exactly (`I = cap` compiles, `I = cap + 1` does not). The decision depends only on
instruction counts, so it is the same on every host.

The defaults (`QoreJIT::getDefaultMaxJITLLVMInstructions()`) are the size of one function that compiles in about 3 s
of CPU on a release build:

|!level|!default cap
|0|780000
|1|103000
|2|115000
|3|112000

The caps are the smaller of the sizes of the slowest kind that compile in 3 s on the two hosts, rounded down; checked
by compiling every kind at the size of each cap on both hosts (three runs, minimum): at most 3 s of thread CPU on
x86-64 at every level (1.6 s at level 0, 2.3 s at level 1, 3.0 s at level 2, 2.6 s at level 3), and on aarch64 (levels
0 to 3: 2.9, 2.1, 3.0 and 3.2 s at sizes of 780000, 103000, 116000 and 117000, a little over the caps of levels 2 and
3). Level 0 is limited by aarch64 (x86-64: 1.38 million); the time at level 0 is code generation only. The timing on a
loaded host varies by about +-10%.

The cleanup frame of the exits (qore#8380, qore#8382) and the slot simplification (qore#8317) are in the measured code.
The simplification leaves the functions with locals on the runtime stack and long call chains as they were; of its
gains, that on native int locals remains (callgrind of the whole run
at level 3, on against off, before and after qore#8350):

|!kind|!before qore#8350|!after qore#8350
|chain, 100 statements|-7.1%|-0.33%
|locals, 200 statements|-10.0%|-0.84%
|budget, 100 statements|-7.4%|-0.06%
|native int locals, 800 statements|-16.9%|-17.0%
|runtime stack, 200 statements|-0.2%|+0.18%
|calls, 200 statements|+0.09%|+0.11%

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
    The instructions that the slot simplification removed are added back exactly (see below), so they do not make the
    size a lower bound: only step events do.
  - A cost that no budget admits is reported as `more than 9223372036854775807`.
  - When a module carries excess exit-cleanup PHI operands (`ExitPhiInputsAttr`, qore#8143), `QORE_JIT_TIMING`
    reports them separately (`(includes N excess exit PHI operands)`, qore#10101) alongside the effective size and
    module instruction count.
- **Pre-lowering split selection:** before full lowering, `jit_split_candidate()` also estimates the size from the IR
  (`qore_jit_estimate_llvm_size()`, qore#10101) of functions with at least
  `QORE_JIT_SPLIT_TARGET_INSTS` IR instructions; functions already over `QORE_JIT_MAX_LLVM_INSTRUCTIONS` by this
  estimate are split on their first promotion without a wasted whole-function lowering, while borderline functions keep
  the post-lowering check and `retryJITCompilationSplit()` fallback. The estimate is meant to be low, but it is no
  bound: a small function can be smaller than its estimate (147 of 54,076 functions of the modules in `qlib`, by at
  most 364 instructions, all with fewer than 1,500 IR instructions). So it only chooses what is split; it does not
  refuse a compile by itself.
- **A split over the budget:** the functions of a split are lowered one after the other, and their cost is added up on
  the way (`jit_check_split_parts()`, qore#10101): when the parts lowered so far are over the budget, the split is
  refused without the lowering of the others and without the one in the size reference mode. The decision is that of
  the whole split, as each part is counted with no more than its size in the size reference mode: the code as lowered
  can be larger by shared catch helpers (`SizeReductions::catch_saved_max`), and a part that has them is not counted,
  and by the code that the cleanup tables add (`SizeReductions::table_added_max`), which is taken off, as are the PHI
  operands of a part with such tables. Debug builds check this for each split that is lowered in both modes
  (`jit_check_part_bounds()`). The reported size is a lower bound (`at least N`), followed by the number of the
  functions counted; such a refusal has no line with the sizes of the split and does not name excess exit PHI
  operands. With `QORE_JIT_CHECK_SIZE_REFERENCE` everything is lowered and the size is exact.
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

Otherwise the code is lowered a second time, in the size reference mode, into a module of its own that is only
measured and then discarded. The second lowering is the lowering alone: it is not optimized or compiled, so it adds
the time of a lowering to the compile, not that of a compile. The cut of the PHI operand budget of the exits (below)
takes it: the closure and method call arguments of `ir/ExitCleanupPhiInputs.qtest` (450 and 150 nested calls) take
about 0.1 s each for it, against more than 1 s for the native compile of the method's.

`QORE_IR_OPT_STATS` prints the lines of the LLVM lowering of the second lowering with the prefix
`IR-OPT-LLVM-REFERENCE:` (`IR-OPT-JIT-REFERENCE-LOWERING:` for the `IR-OPT-JIT-LOWERING:` lines;
`QoreIRToLLVM::llvmStatsPrefix()`), so that the `IR-OPT-LLVM:` lines of a function in one compile are those of the
code that compiles (`ir/ExitCleanupPhiInputs.qtest`, `ir/JITCleanupFrameCost.qtest`; qore#8143).

The slot simplification below records the instructions that it removes exactly, for each function
(`SizeReductions::slot_saved`). They are added to the size of each function before its cost is taken, so they do
not force a second lowering by themselves: with only those reductions, the lowered module with them is the reference;
with step events too, the rules above apply to the module with them. The release of locals with the cleanup table, a
split function with step events, bodies copied or removed after the lowering (`body_changes`), and a recorded function
that is not defined in the module still lower the code again. `QORE_JIT_CHECK_SIZE_REFERENCE` makes the second
lowering for every compile with reductions and, with `QORE_JIT_TIMING`, reports whether each function's reference size
is its lowered size plus its recorded reductions; debug builds assert it whenever the second lowering is made for a
module whose reductions are only those of the slots and step events.

## The PHI operands of the exits

A PHI is one instruction, but the PHI elimination and the register allocation of its operands grow with their number.
The exit of a function is reached from each of its calls that can raise an exception, and the temporaries, locals and
iterators that its exits release inline are merged there with one operand for each edge. So the size of a function
that the budget compares includes these operands over the PHI operand budget of the exits
(`QORE_JIT_EXIT_CLEANUP_PHI_INPUTS`, 16384 by default; Refs qore#8143): the functions that the cost model was fitted
on have up to about as many operands, which their measured compile times include. The lowering counts them
(`exit_phi_inputs`) and gives those over the budget to the JIT's budget with the function attribute
`QoreIRToLLVM::ExitPhiInputsAttr`, which `qore_jit_module_sizes()` adds to the instructions of the function:
- the temporaries released inline at the exits (`inlineExitCleanupCalls()`): each times the edges into the exit of its
  call, once at an exit where several calls release it;
- the locals and the iterators that the exits release inline (`prepareBoxedExitCleanupArray()`,
  `prepareIteratorCleanupArray()`): their number times the edges into the exits.

The size reference mode releases inline what the PHI operand budget of the exits
leaves to calls, so the budget counts the operands of the inline form. The 450
nested closure call arguments of `qore/stack/CallStackGuard-3.qtest` lower to 51040 instructions (qore#8411 made them
about 1700 smaller than the 52759 before it, under the level-3 cap of 52000 of that time; the cap is 112000 now) and have 72032 PHI operands in that form
(32 temporaries x 2248 edges, and the return), 55648 over the budget: with them, 106694, they stay on the IR tier,
as they did before qore#8411 (with the caps of that time). Their native compilation took 5.7 s with the operands and over 60 s on a CI runner. The
functions of the perf rows have at most 2480 operands (`pv`, `pl`, `pt`), and their sizes are as they were.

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
remain); measured before the early refusal of a split (qore#10101), which leaves out the size reference lowering and
most of the lowering of the first one:

|!fixture|!compiled natively|!default budget
|`ir/arith-parse-result-types/arith-result-cases.q`|228.0e9|37.5e9
|`ir/union-comparisons/union-comparison-cases.q`|144.5e9|19.2e9
|`ir/union-comparisons/or-nothing-comparison-cases.q`|135.9e9|17.9e9

**A split function just under the default budget**:
- the function: the 100-statement fixture of `ir/JITLLVMBudget.qtest`, split into 5 parts with
  `QORE_JIT_SPLIT_TARGET_INSTS=650`;
- its effective size: 51973 LLVM instructions, against the level-3 default of that time, 52000 (it is 112000 now);
- its compile: about 1.6 s of CPU (three runs: 1.77, 1.72 and 1.72 s of user time for the whole run, against 0.10 to
  0.13 s with the compile skipped).

The model predicts about 2.9 s, so it is conservative for a module of several smaller functions.

## Follow-up

The passes that make the quadratic term are register allocation (`RegAllocBase::allocatePhysRegs`, 22% to 40% of
the compile of 800 to 1600 straight-line statements, growing 6x to 11x per doubling) and, for functions with many
promotable locals, `SROA`, `PromoteMemToReg` and `IDFCalculator` (about 4x per doubling together). The slot
simplification (qore#8317) and the cleanup slots in the cleanup frame (qore#8350) removed most of the second part,
and the late lowering of the cleanup frame (qore#8380, below) the walks of SROA over its users. Code generation
(`llc`) was most of the rest for large functions on x86-64, through the PHIs of the merged exit (qore#8382, below).
The caps of that time were fitted before that change; they were refitted after it (qore#8626, above). A change that shortens the live ranges of the
values that cross the calls of long straight-line code, or reuses the slots of the frame (qore#8381), would lower `b`
for the rest and could raise the caps.

## The cleanup frame

The temporaries that the exits of a function release with a table are slots of its cleanup frame
(`QoreIRToLLVM::finalizeCleanupFrame()`). LLVM's function passes walk the users of the frame (the address of each
slot, the memset that clears it and each helper call given it) and the uses of the slot addresses, so these must grow
linearly with the function. `QORE_IR_OPT_STATS` prints a `cleanup-frame` line for each function with its slots, the
users of the frame and the uses of the slot addresses as lowered (before the slot simplification);
`ir/JITCleanupFrameCost.qtest` checks that they grow linearly and that the frame has a few users besides the slot
addresses for each statement (the calls that release the temporaries of a statement with a table of their own,
qore#8350).

The optimizer does not see the frame as an alloca (qore#8380): `finalizeCleanupFrame()` makes it with a call of
`qore.frame.new`, which `QoreIRToLLVM::lowerCleanupFrames()` makes an alloca after the optimization passes, before
the code generation of the JIT and of qcc (see the cleanup frame in
[`qore-jit-aot-current-state.md`](qore-jit-aot-current-state.md)). The users of the frame are the same, but SROA, which
walks every use of an alloca on each of its runs (it has no limit, see below), and the passes that look for allocas no
longer walk them. The `cleanup-frame` line ends with `frame=intrinsic` (or `frame=alloca` with
`QORE_JIT_DISABLE_FRAME_INTRINSIC`, for diagnosis only), and a `cleanup-frame-lowered` line follows for each lowered
frame. Measured with callgrind of `opt -passes='default<O3>'` on the lowered modules of the 400-statement functions
of #8317 (LLVM 21):

|!function|!alloca|!qore.frame.new|!change|!launder (not adopted)
|rtstack-400 (2826 slots)|26.02e9|22.71e9|-12.7%|22.73e9
|calls-400 (2004 slots)|16.67e9|15.10e9|-9.4%|15.19e9

The machine code of these functions and of their 800-statement forms is identical with either frame (llc -O2) when
lowered in the lab, as is the optimized IR apart from the form of the alloca. In the JIT and in qcc, a function whose
locals stay on the runtime stack keeps some accesses to the frame that the alloca loses, as dead-store elimination, GVN
and EarlyCSE use rules that hold only for allocas (see the cleanup frame in
[`qore-jit-aot-current-state.md`](qore-jit-aot-current-state.md)): dead stores of zero to slots before the exits, the
release of slots that still hold the zeros of the memset on the stack-overflow path, and the whole memset. `noalias` on
the result of the call gave the same code at a slightly higher cost (22.72e9 for rtstack-400), so it is not used. Hiding
the frame with `llvm.launder.invariant.group` saved about as much but changed the code: the launder is an escape of the
frame at the entry, so TailCallElim marked no call after it. The lowering instead clears the `tail` markers that
TailCallElim gave because it did not see an alloca (the memset of the frame, at least), so the markers are those of the
alloca.

## The merged exit

Every exception check of a function branches to its merged exit, which releases the temporaries released inline at
the exits and the boxed-local cleanup values. As allocas, SROA promoted them into PHIs with an incoming value for each
edge of the exit (PHI incoming values, one per predecessor of the optimized exit, nearly all the constant 0: 2063
to 8063 in the rtstack functions of 200 to 800 statements, 999 to 3999 in the calls functions), and x86-64's register
coalescer is quadratic in those: for each copy of the constant that PHI elimination puts in a predecessor,
`reMaterializeTrivialDef()` calls `updateRegDefsUses()`, which walks every def and use of the PHI's register (65092
calls and 525 million operand visits, 44.6% of llc's instructions for rtstack-800).
aarch64 copies zero from `xzr`, which is not rematerialized. Above `DefaultExitFrameSlotEdges` (256) edges into the
merged exit, those allocas are slots of the cleanup frame (`QoreIRToLLVM::finalizeExitFrameSlots()`, see the cleanup
frame in [`qore-jit-aot-current-state.md`](qore-jit-aot-current-state.md)), which the optimizer does not promote, so
the largest PHI has a few incoming values. `QORE_IR_OPT_STATS` gives `exit-edges=<E> exit-slots=<K>` on the
`cleanup-frame` line; `QORE_JIT_EXIT_FRAME_SLOT_EDGES` sets the threshold (0 turns it off). Measured in the lab on the
optimizer input of the JIT (LLVM 21, `opt -passes='default<O3>'`, the frame lowered and its slot addresses sunk, then
`llc -O2`; callgrind instructions):

|!target|!function|!opt|!llc before|!llc after|!opt + llc
|x86-64|rtstack-200|+0.9%|36.29e9|14.13e9 (-61.1%)|-48.6%
|x86-64|rtstack-400|+1.1%|113.3e9|38.18e9 (-66.3%)|-54.7%
|x86-64|calls-200|-1.2%|15.89e9|8.97e9 (-43.6%)|-31.3%
|x86-64|calls-400|-1.1%|43.33e9|22.16e9 (-48.9%)|-36.6%
|aarch64|rtstack-200|+0.8%|16.55e9|13.15e9 (-20.5%)|-13.0%
|aarch64|rtstack-400|+1.0%|43.22e9|34.45e9 (-20.3%)|-12.8%

The register coalescer goes from 35-69% of x86-64's llc to under 4%, and `.text` falls by 24-31% on x86-64 rtstack
and 5-23% on aarch64 (within 1.3% on calls). Demoting the large PHIs to stack slots after the optimizer instead got
most of the speed but grew `.text` by up to 23%, as it stores the incoming value in every predecessor; the frame slots
keep only the stores that the code already has. The functions of the perf rows have merged exits under the threshold,
so their code is unchanged.

The edge count (`QoreIRToLLVM::exitEdges()`) is an estimate of the exit that the optimizer makes, not a bound in either
direction: it counts the direct predecessors of the four heads of the exit before the optimizer merges blocks, so the
exception edges that reach `error_return` through release chains, the `exception_receivers` switch or the edges that
restore the implicit context are not counted, while some counted edges are merged away (calls-400 counts 2405 edges
and has about 1999 PHI incoming values after optimization; rtstack-400 4075 and about 4063). A function can be under
the threshold by the count and still have a larger exit after merging, or the reverse; that costs compile time only,
never correctness, as the code does the same either way. The JIT and qcc lower the same function differently, so their
counts differ (calls-60: 365 in the JIT, 243 in qcc): the rule and the threshold are the same in every mode, the code
is not.

The moved slots are permanent 8-byte slots of the frame, without the lifetime markers that the allocas had, so they
take stack for the whole call: `exit-edges=315 exit-slots=217` is about 1.7 KB of frame, and deep recursion through
such a function uses that much more stack per call.

## LLVM's per-pass limits

The budget bounds the compile cost of a module as a whole because LLVM bounds only some of the walks of its passes.
These are the limits that the walks of the passes have in LLVM 21 (`release/21.x`), the release the measurements
above used. A pass with a limit gives up (or answers conservatively) past it, so its cost per query is bounded, but
the number of queries still grows with the function; a pass without one walks everything:

|!option|!default|!what it bounds
|`capture-tracking-max-uses-to-explore`|100 (150 on `main`)|the uses that capture tracking walks before it assumes a capture (CaptureTracking.cpp)
|`memssa-check-limit`|100|the clobber walk of MemorySSA (MemorySSA.cpp)
|`dse-memoryssa-scanlimit`|150|the accesses that DSE scans for each store (DeadStoreElimination.cpp)
|`dse-memoryssa-walklimit`|90|the MemorySSA steps of DSE for each store
|`dse-memoryssa-partial-store-limit`|5|the partial stores that DSE merges
|`dse-memoryssa-defs-per-block-limit`|5000|the definitions of a block that DSE considers
|`dse-memoryssa-path-check-limit`|50|the blocks of the path checks of DSE
|`memdep-block-scan-limit`|100|the instructions that MemoryDependenceAnalysis scans in a block
|`memdep-block-number-limit`|200|the blocks that MemoryDependenceAnalysis scans
|`gvn-max-num-deps`|100|the dependences of a load that GVN looks at
|`gvn-max-block-speculations`|600|the blocks that GVN speculates through
|`gvn-max-num-visited-insts`|100|the instructions that GVN visits for a load
|`gvn-max-num-insns`|100|the instructions of a block that GVN looks back through
|`earlycse-mssa-optimization-cap`|500|the MemorySSA queries of EarlyCSE
|`instcombine-max-sink-users`|32|the users that InstCombine considers for a sink
|`instcombine-maxarray-size`|1024|the arrays that InstCombine looks into
|`dom-conditions-max-uses`|20|the uses of a value that the dominating-condition queries look at (ValueTracking.cpp, `main`)
|SROA|none|every use of each alloca, on each run (`AllocaSlices`; a call given the address only marks it escaped, and the walk goes on); the only option is `sroa-skip-mem2reg`

SROA was what the users of the cleanup frame cost (above). The caps of the budget (above) are measured on whole
compiles, so they include what these limits leave.
