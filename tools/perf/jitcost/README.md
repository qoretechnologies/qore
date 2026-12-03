# JIT compile cost

`jitcost.sh` measures what the JIT costs to compile a Qore statement, in host instructions (callgrind `Ir`), at each
JIT optimization level (`QORE_JIT_OPT_LEVEL`). The callgrind rows (`../cgrows`) measure the code that the JIT
generates; this tool measures the compiler, which every function that the JIT compiles pays for (qore#8142).

## Usage

```sh
# the cost per statement of a build at each level
tools/perf/jitcost/jitcost.sh build
# of a build and a base build with the delta, at levels 0 and 3, in count slots
LEVELS="0 3" JITCOST_WRAP="qbuild --count --" tools/perf/jitcost/jitcost.sh ~/tmp/qb/build ~/tmp/qa/build
```

`jitcost.sh <build> [<base build>]` prints `L<level> <Ir per statement>` for one build, and
`L<level> <base> <new> <delta>` for two, one line per level in the order of `LEVELS`; a run that fails prints `-` and
its error, and the tool then exits with 1. `<build>` is a build directory with `qore` and `libqore` (a Release build
for numbers that compare with the rows).

## Method

The tool writes two probe functions of `JITCOST_N0` and `JITCOST_N1` statements (24 and 48 by default). The statements
cycle through a declaration, an arithmetic update, an `if`, a `sprintf()` call, a short `for` loop and a method call.
It runs each probe once under `valgrind --tool=callgrind` in JIT mode with `QORE_JIT_SYNC_COMPILE=1`. The cost per
statement is the difference of the two runs' instruction counts divided by the difference of their sizes, so the
startup, the parse and the run of the rest of the script cancel out. The probe is the one of the qore#8142
measurements: on its Release build (LLVM 22.1.8, x86_64), level 0 cost 2.1M instructions per statement once the code
generation followed the level, and levels 1-3 about 32M-50M.

## Environment

|Variable|Default|Meaning|
|---|---|---|
|`LEVELS`|`0 1 2 3`|the JIT optimization levels|
|`JITCOST_N0`, `JITCOST_N1`|24, 48|the numbers of statements of the two probe functions|
|`JITCOST_VALGRIND`|`valgrind`|the valgrind command|
|`JITCOST_WRAP`|unset|a command prefix for each run, ex: `qbuild --count --`|
