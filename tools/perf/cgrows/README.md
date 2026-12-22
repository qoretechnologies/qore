# Callgrind rows

The callgrind "rows" are the instruction counts per loop iteration that accept or reject a performance change: each
row is one loop of a bench script in `bench/`, run in one execution mode, and its value is the number of instructions
(callgrind `Ir`) that one iteration of the loop takes.  The counts do not depend on the load of the host, so a row
measures a change of a few instructions per iteration that no timing can show.

- `cgmin.sh` measures one row of one build: the minimum over 5 allocation layouts.
- `rows.sh` measures a list of rows of a build, or of a build and a base build with the delta.
- `bench/*.q` are the bench scripts.

The tool was kept outside the repository until qore#7193 (as `cgmin2.sh` and the same bench scripts); its row names,
scripts and output format are unchanged.  Its values are the same except where the old layouts were sensitive to the
addresses of early strings (see [Layouts](#layouts)), and except that a value is now rounded instead of truncated, so
that a jit value such as 3489.98 is printed as 3490 where the old tool printed 3489 (see [Method](#method)).

## Usage

```sh
# one row: the instructions per iteration of the loop "fc" of bench-func.q in ir mode, the minimum of 5 layouts
tools/perf/cgrows/cgmin.sh build tools/perf/cgrows/bench/bench-func.q fc ir
# the per-layout values on stderr, with two decimals
CGROW_VERBOSE=1 CGROW_DECIMALS=2 tools/perf/cgrows/cgmin.sh build tools/perf/cgrows/bench/bench-member.q mr ast

# the standard rows of a build in ast, ir and jit
tools/perf/cgrows/rows.sh ~/tmp/qa/build
# the standard and batch rows (ROWS=all), of a build and a base build, with the deltas, 8 cells at a time in count slots
ROWS=all P=8 CGROW_WRAP="qbuild --count --" tools/perf/cgrows/rows.sh ~/tmp/qb/build ~/tmp/qa/build
# chosen rows and modes
ROWS="bench-member.q:mr bench-member.q:pi" MODES="ir jit" tools/perf/cgrows/rows.sh ~/tmp/qb/build ~/tmp/qa/build
```

`cgmin.sh <build> <script> <row> <mode>` prints one number.  `<build>` is a build directory with `qore` and `libqore`
(and `qcc` for the aot modes); `<mode>` is `ast`, `ir`, `jit` or `tiered` (`qore --exec-mode`), or `aot0` .. `aot3`
(an executable that the build's `qcc -O<n>` built from each layout of the script).

`rows.sh <build> [<base build>]` prints `<script>:<row> <mode> <value>` for one build, and
`<script>:<row> <mode> <base value> <value> <delta>` for two, one line per row and mode in the order of `ROWS` and
`MODES`; a cell that fails prints `-` and its error, and `rows.sh` then exits with 1.

Run the tool on a host where valgrind runs the build (Linux; valgrind 3.25 or later), with `ulimit -c 0`, and on the
build hosts in their count slots (`qbuild --count`), which run work whose results do not depend on the load.

## Method

A row's value is computed from two runs of the script under `valgrind --tool=callgrind`: one with `N=2000` iterations
of the loop and one with `N=22000`.  The difference of their total instruction counts over 20000 is the count of one
iteration: parsing, startup, compilation (`QORE_JIT_SYNC_COMPILE=1` makes the jit mode compile before the loop runs)
and exit cancel out.  The value is printed rounded to an integer (`CGROW_DECIMALS` for decimals).  The old tool truncated it; the
values of the jit mode differ from an integer by a few hundredths between layouts and builds (ex: 825.99 and 826.00),
which truncation printed as a difference of 1.  The values that are integers are the same as before; awk rounds a
value of exactly .5 to the even integer (ex: 4191.5 to 4192, 4190.5 to 4190).

The two runs get `N` as numbers of the same width (`N=02000` and `N=22000`; `ENV.N.toInt()` reads `02000` as 2000), so
that their environments have the same size, as the environment's size moves the heap (see [Layouts](#layouts)).

### Layouts

The interpreter's costs depend on the addresses of its objects: its pointer-keyed hash tables collide or not, and
glibc's `strcmp()` (`__strcmp_avx2`) takes a slower path when the bitwise OR of the offsets in their pages of the two
strings it compares is within 128 bytes of the end of a page, which is often the case for two strings that are not
(each of bits 7 to 11 of the OR is set in 3 of 4 address pairs).  One build can thus measure some instructions more or
less than another for the same code, only because a change elsewhere moved its allocations, and two hosts (whose
environments, and so heap layouts, differ) can measure one build differently.  To measure the code, not the layout,
the tool runs each row in 5 layouts and takes the minimum: the cheapest layout is the one without such penalties.

Layout `k` (0 .. 4) changes the run in four ways:

- the **environment pad**: the runs get the variable `CGROW_ENV_PAD` of `k * 816` characters (empty in layout 0); the
  environment is copied to the heap at startup, so this moves the allocations made before the script is parsed.  The
  rest of the environment is the caller's, the same for every layout and for both builds of a comparison;
- the **script pad**: after the first line (`%modern`), before anything else of the script is parsed, a constant
  string of `k * 816` characters (`const CGROW_PAD = "ppp...";`), which moves the allocations of the script, the
  classes it declares first and their member names among them (816 bytes is about a fifth of a page);
- the **dead statements**: `k` statements `if (False) { f(<i>); }` after each `int t = 0;` (the start of each loop
  function), which change what the parse allocates between the objects of the loop's function;
- the **loop pad** (`k` > 0): one more dead statement there, `if (False) { f("lll...".size()); }` with a string of
  `k * 1232` characters, which moves the strings of the loop (ex: the member name in `o.x`) relative to those of the
  classes declared before it (the member name in the class), so that the two strings that `strcmp()` compares change
  their relative offsets too, not only their common one.

None of them changes what the loop executes: the pads are data that no code reads, and the dead statements are not
executed (the parse removes them, or they branch on a constant).  With `CGROW_PAD=0` there are no pads, and layout 0
is the script as it is: the layouts of the old tool, to compare with values measured before.

The old tool had only the dead statements, so the strings allocated before the loop functions, such as member names,
had the same addresses in all 5 layouts.  The size of the environment is enough to move them: with an extra
environment variable of 704 or 3968 bytes on one host, the old layouts measured every member row (`bench-member.q:mr`,
`mw`, `pr`, `pi`, in ast, ir and jit) 17 to 19 instructions higher for one build than for its base in all 5 layouts,
which is no change in the code (the member rows of batch AS measured on another host, qore#7193).  With the script
pad alone, `bench-member.q:mw` in ir still missed its minimum in all 5 layouts under some environments (by 2 to 11
instructions, all of them in `__strcmp_avx2`), because the two strings it compares moved together; with all four,
every member row measured the same minimum for both builds under each of 16 environment sizes from 0 to 3840 bytes.
The rows whose values do not depend on such addresses measure the same with and without the pads.  This validation
covered the ast, ir and jit modes; in the aot modes, each layout's pads and dead statements are compiled into its
executable (and the environment pad is in the executable's environment), but the aot modes' layouts have not been
validated (the validated trees had no qcc).

Some of these tables no longer depend on addresses: the IR interpreter's tables of the locals of a call (the locals that
its caller instantiated, `QoreIRLocalProbeSet`; the function's own locals; and the locals that the call instantiated,
`IRLocalVarSet`), which `ensureLocalInstantiated()` and `cleanupInstantiatedLocals()` look up for each local of a call,
are keyed by the locals' declaration numbers (qore#7924), so their lookups cost the same in every layout; before, a
collision of two locals' addresses cost 7 to 14 instructions per probe or chain step, which moved the ir rows between
layouts.

When a delta of a row in one mode decides something, check its per-layout values with `CGROW_VERBOSE=1`.

### Comparing two builds

- Build both trees with the same compiler, flags and build type (`-DCMAKE_BUILD_TYPE=Release`; the rows of the
  performance work also use `-DSINGLE_COMPILATION_UNIT=1 -DQORE_QCC_TEST_HOOKS=ON`), in the same environment.
- Put the trees at **paths of equal length** (ex: `~/tmp/q6126p0` and `~/tmp/q6126p1`): libqore embeds the paths of
  its source files (assertion and location strings), so a longer path shifts the library's string data, and with it
  the alignment of the strings that `strcmp()` and the hash functions read; trees at paths of different lengths can
  differ by a few instructions per row that come from no change in the code.  The build path also moves the heap:
  the runs' `LD_LIBRARY_PATH` (the build directory) is in the environment, which is copied to the heap (`ENV`), and
  so is the path of the `qore` binary (`argv[0]`, in `QORE_ARGV`), so a longer path shifts the early heap
  allocations too.
- Run both builds' rows on the same host, in the same session, with the same environment (`rows.sh` with a base
  build does so).
- A delta of a row is a change of the code only if it persists: a delta of a few instructions in one row and mode
  that the others do not show is checked with `CGROW_VERBOSE=1` (the per-layout values) before it is reported.

## Environment

`cgmin.sh`:

|Variable|Default|Meaning|
|---|---|---|
|`CGROW_LAYOUTS`|5|the number of layouts|
|`CGROW_PAD`|1|1: the pads grow with the layout; 0: no pads (the layouts of the old `cgmin2.sh`)|
|`CGROW_PAD_STEP`|816|the script pad's growth per layout, in characters|
|`CGROW_ENV_PAD_STEP`|816|the environment pad's growth per layout, in characters|
|`CGROW_LOOP_PAD_STEP`|1232|the loop pad's growth per layout, in characters (0: no loop pad)|
|`CGROW_N0`, `CGROW_N1`|2000, 22000|the iterations of the two runs|
|`CGROW_DECIMALS`|0|0: the value rounded to an integer; n: n decimals|
|`CGROW_VERBOSE`|unset|1: also print `layout <k> <value>` for each layout on stderr|
|`CGROW_VALGRIND`|`valgrind`|the valgrind command|
|`CGROW_KEEP`|unset|a directory to copy each layout's script to (`layout-<k>.q`)|

`rows.sh` (and those of `cgmin.sh`, which it passes on):

|Variable|Default|Meaning|
|---|---|---|
|`ROWS`|`standard`|the rows as `<script>:<row>` words, or `standard` (the standard rows) or `all` (the standard rows and those of the batch rows: `mse mmse pv pl pt mr mw pr pi`, `bench-cf.q`'s `cf cfa`, `bench-implicit.q`'s `mi ms si` and `bench.q`'s `fp ff`)|
|`MODES`|`ast ir jit`|the modes|
|`P`|4|the number of cells run at a time|
|`CGROW_WRAP`|unset|a command prefix for each `cgmin.sh` run, ex: `qbuild --count --`|
|`CGROW_QCC_FLAGS`|(none)|extra flags that the aot modes give to `qcc` (separate words), ex: `-g` to measure code compiled with debugging (qore#7697)|

## Rows

A row is named by its script and loop (`bench-func.q:fc`); names repeat between scripts (`bench-s.q:mr` is not
`bench-member.q:mr`).  The **standard rows**, which every performance change reports, are `bench.q:fs`,
`bench-func.q:fc`, `bench-func.q:sc`, `bench-method.q:m`, `bench-map.q:mp` and `bench-map.q:mm`, in ast, ir and jit.

| Script | Rows | Loops |
|---|---|---|
| `bench.q` | `fs` `fp` `ff` `cp` `cf` | self calls in a final class (`self.m(i)`, `m(i)`, `m(f(i))`) and in a class (`m(i)`, `m(f(i))`) |
| `bench-func.q` | `fc` `sc` `mf` | a function call, a static method call, `map` calling a function over 4 elements |
| `bench-method.q` | `m` `cr` `mse` `ma` | a method call, a call reference call, a method call with a call as argument, with an untyped local as argument |
| `bench-map.q` | `mp` `mm` `mmse` | `map` of an expression, of a method call, of a method call with a call as argument, over 4 elements |
| `bench-pseudo.q` | `pv` `pl` `pt` `ps` `tr` `lw` `ix` `il` `jl` `jf` `jm` | pseudo-methods: without an intrinsic, `<string>::length()`, `<int>::typeCode()`; `<string>::split()` and `trim()` of a string local, which AOT code calls without an argument list (qore#5578); `<string>::lwr()` of a string local, a fast path, `index()` of a string local and of its `lwr()` (qore#7711); `<list>::join()` and `join()` of a `list<string>` local and `<list>::join()` of a map of it, a fused join (qore#7731) |
| `bench-member.q` | `mr` `mw` `pr` `pi` | a public member read and write, a private member read in the class's method, a base class's private member read on a subclass object (qore#6760) |
| `bench-pin.q` | `pu` `pn` `pc` | a call that chooses the code of a member before its arguments (qore#8409, qore#8419, qore#8536): a method called on an untyped receiver with a side-effecting argument, which pins the code of a member of the name first and finds none (`pu`); the control, the same call on a receiver of the class, which the parser resolves and which is not pinned (`pn`); a member that holds a closure, called the same way, which the pin finds (`pc`) |
| `bench-captured-write.q` | `cw` `cwf` `lw` | a write of an int that a closure captured: by the closure in its loop (`cw`), by the frame that created it in its loop (`cwf`), and the control, a write of a plain local int (`lw`); the write check of a variable that a registered closure captured (qore#7937) adds its cost to `cw` and `cwf` |
| `bench-cf.q` | `cf` `cfa` | `call_function()` of a call reference, `call_function_args()` with one argument (qore#6052) |
| `bench-funcref.q` | `fr` `fr0` `cl` `clc` | a call through a reference to a function of one int parameter, of no parameter, given to the loop's function as a typed parameter (qore#5578); a call of a closure of one int parameter without captured variables, with one captured int, given the same way (qore#5578 A2) |
| `bench-callref.q` | `fr` `fr0` `cr` `sm` `br` `cf` `cfa` `cl` `clc` `mpr` | calls of a function reference with and without an argument, of an object method reference, a static method reference and a builtin function reference, `call_function()` and `call_function_args()` of a function reference, calls of a closure and of a closure with a captured local, `map` with a function reference over one element (qore#7028) |
| `bench-instanceof.q` | `io` `iom` | two, six `instanceof` checks of objects of as many classes; in aot modes a hit of the type cache of the AOT runtime (qore#7416) |
| `bench-enum.q` | `ok` `osz` `ofk` `oel` | an object's keys, `size()`, `firstKey()`, `elements` (qore#7048) |
| `bench-lvalue.q` | `rl` `rh` `dh` `ri` `la` | `remove` of a list element, of a hash key, `delete` of a hash key, `remove` of a large int local, int assignment |
| `bench-s.q` | `cv` `ci` `cs` `up` `um` `ua` `cc` `lp` `lr` `mp` `mr` `gp` `gr` `hp` `hr` | float to int conversions (qore#6181), unary plus and minus (qore#5712, qore#6132), a class cast, post and pre increment of a local, member, global and hash key (qore#6199) |
| `bench-hasheq.q` | `hes` `her` `hsw` `hfv` `hfk` `hhe` `hhr` | `==` of two equal 26-key hashes with the keys in the same order, in reverse order, with the first two keys swapped; with the first value different, the first key different; `===` with the keys in the same order, in reverse order (qore#7266) |
| `bench-enummember.q` | `eqs` `eqd` `eqx` `eqy` | `===` of a member with itself, of two members of one enum, of the same member from the declaration of a module and from the copy of it that a Program imports, two different members from those two declarations (qore#8633) |
| `bench-gen.q` | `gr` `gc` `cr` `cc` `gn` `gl` `gh` `gk` `gm` `gx` `gv` | generic code at runtime (qore#6126): generic locals, closures, calls, classes, casts, with concrete controls (`cr`, `cc`) |
| `bench-mortal.q` | `ml` `mh` `il` `mo` | typed containers of mortal derived types (qore#6419): a call of a function of a Program created with `Program::constructor()` that makes and releases a `list<Foo>`, a `hash<string, Foo>` of its own class, with controls of an immortal `list<int>` and an object of the class |
| `bench-weak-assignment.q` | `member` `hash` `list` `variable` | a weak assignment (`:=`) from a public member, a hash key, a list element and a local (qore#7301) |
| `bench-loop.q` | `tw` `tf` `te` `tn` | tight loops of an integer addition (the cancellation check of each iteration, qore#5578): `while`, `for`, `foreach` over a range, a `for` loop of 4 iterations in a `for` loop |
| `bench-ref.q` | `rf` `ru` `rw` `rh` `rm` `rs` `rr` `rp` | calls with reference parameters (qore#7271): a function with a `reference<int>` parameter, an untyped `reference` parameter, one that assigns through its `reference<int>` parameter, one with a `reference<hash<auto>>` parameter, a method and a static method with a `reference<int>` parameter; a function that reads its `reference<int>` parameter, and one that reads its `int` parameter three times (qore#8274) |
| `bench-temporary.q` | `tl` `th` `thc` | a temporary `list<int>` pair read with an index of `(x & 1)`, a temporary `hash<string, int>` read with a key that a conditional chooses from two literals, and with a constant key (qore#5578) |
| `bench-owning.q` | `sf_try_w` `s_try_w` `m_try_w` `mf_try_w` `sf_w` `sf_try_r` | a call that owns a temporary list argument that the method writes: a final static, a static, an instance and a final instance method in a try block, a final static method outside one, a final static method that only reads it (qore#7043, #6860) |
| `bench-listmut.q` | `lm` `lms` `lp` | a `list<int>` local built with `push` and changed with `+=` and with `-=` on the element pushed, as in the `list_mutate` kernel of `bench/runtime-comparison`, and the same loop reading the element without changing it (qore#5578) |
| `bench-buffer.q` | `bw` `bv` `bvw` | a plain `buffer<int64>` (no module holds it): an element written in place and one read, a view made with `view()` and released, and a view made, written through and released (qore#9576) |
| `bench-intlistpush.q` | `ip` `iw` `ib` | an int pushed to a fresh `list<int>` local in place: a small native int, a native int wider than 48 bits, a wide int read from a list element (qore#5578) |
| `bench-generic-dot.q` | `gd` | a generic method called with explicit type arguments (`o.echo<int>(i)`) through a dot-eval site, whose explicit type arguments AOT code finds on every call (qore#5578) |
| `bench-args.q` | `one` `eight` `sixteen` `seventeen` `thirtytwo` | a call of a function of 1, 8, 16, 17 and 32 int parameters: the IR interpreter passes up to 8 arguments in its C++ frame and counts the slots of up to 16 by a scan, more in the thread's scratch storage (qore#5728) |
| `bench-objpseudo.q` | `ou` `oc` `ot` | pseudo-methods of objects whose class has no method of the name (qore#8144): `uniqueHash()` of a `Socket` local, `className()` of an object of a user class, `typeCode()` of an object in an untyped local |
| `bench-pseudo-noargs.q` | `un` `uz` `uh` `ut` `ua` | pseudo-methods called without arguments on untyped locals (qore#7936): `<string>::isEncodingValid()`, `<string>::size()`, `<hash>::empty()`, `typeCode()`; `<string>::substr()`, a call with an argument, for comparison |
| `bench-objmethod.q` | `om` `sm` `dm` `pm` `mm` `gm` | calls at a pseudo-method call site of objects whose class defines a method of the name (qore#8160): `className()` of an `object` local of a class that defines it, `uniqueHash()` of a `Socket` local holding an object of a subclass that defines it; an ordinary method of an object in an untyped local (a call by a name that is not that of a pseudo-method); the same call of objects of 3 classes (a polymorphic site that the site's cache holds) and of 6 classes (a megamorphic site, more than it holds); a call of a name that the class has no method of, which its `methodGate()` handles (qore#8163) |
| `bench-floatacc.q` | `fl` `fi` `fd` `fs` `fr` | `+=` on a `float` local (qore#5578) with a `float` local, an `int`, a `float` function's call and a `float` static method's call as operand, which native code adds natively, and a `code<float()>` call reference's result, which native code adds too, converting it as `+=` does (a char as its one-character string) |
| `bench-foldlist.q` | `fu` `fuc` `fuf` | a `foldl` over an untyped list of 2000 elements (the iterator path of the fold), with no handler in the function: `$1 + $2`, `$1 + ($3 ?? 0) + $2`, `f($1) + $2` (qore#7930); one iteration is millions of instructions, so measure it with `CGROW_N0=20 CGROW_N1=220` |
| `bench-foldpipe.q` | `pm` `ps` `pmi` `pmo` `pso` | a `foldl` over a fused pipeline of 100 elements, with no handler in the function: `$1 + $2` over a `map`, a `select`, a `map` of an iterator; a fold that keeps the object with the larger `v` (`$1.v > $2.v ? $1 : $2`) over a `map` of objects that gives objects and over a `select` of objects whose elements become the fold's elements (qore#7974); measure `pmo` with `CGROW_N0=20 CGROW_N1=220` |
| `bench-fold.q` | `fs` `fp` `fn` `fx` `fr` `ms` | folds of a `list<int>` of 4 elements whose first element changes in each iteration: `foldl` of a sum, a product, `min()` and `max()`, `foldr` of a sum, and `foldl` of a sum of a `map` of the list (a fused fold), with results within 48 bits, the common case of the native fold loops, which release a boxed result outside the immediate int range (qore#8367) |
| `bench-foldphi.q` | `fpi` `fph` `fpl` `frh` `fpp` | a fold over 8 objects whose expression reads the accumulator and the element through Phis (`($3 ?? $1).v`, `($3 ?? $2).v`): `foldl` over an iterator, the same in a try block, `foldl` over an untyped list, `foldr` over a list in a try block, `foldl` over a `select` of an iterator (qore#8050, qore#8075) |
| `bench-scalar-return.q` | `ri` `rf` `rb` | a function of an `int`, `float` and `bool` return type returning an untyped list element that is an immediate of exactly its type, which AOT code returns without the return filter (qore#5578) |
| `bench-scalar-assign.q` | `af` `ab` `ti` | a `float` and a `bool` local assigned the untyped result of a call that is an immediate of exactly its type, which native code stores without the assignment's check, and the checked `int()` of an untyped parameter that is a float, which native code converts inline (qore#5578) |
| `bench-implicit.q` | `mi` `ms` `si` | `map` of an int list and of a string list, `select` of an int list, over 4 elements, whose expressions read `$2` (`NOTHING` for `map` and `select`), so that each element pushes and pops a list of implicit arguments in the compiled modes, which do so only when an expression needs the list (the AST interpreter always does; qore#7917) |
| `bench-dispatch.q` | `qp` `qs` `vm` `cp` `pm` `pf` | method calls that native code dispatches at run time (qore#8060): `Queue::push()` and `Queue::size()` of a builtin class, a method of a class called on an object of a subclass that overrides it (found by name), `copy()` of an object; method calls that the runtime dispatches (qore#5578 step 5a-4): a call on a typed parameter of an int method with more overrides than AOT code calls inline, and the same with a float method; in aot modes the runtime calls the overrides' native entries |
| `bench-file.q` | `fo` `st` `di` `fos` `sts` `dis` | file policy checks of code that no sandbox governs: a `File` open and close (2 policy lookups), `hstat()` of a file (1), `Dir::chdir()` and `listFiles()` (4); the same after a sandbox is attached to another Program, so that sandboxed code exists in the process (qore#6942) |
| `bench-xpgm.q` | `xfr` `xcl` `xlc` | a call through a reference to a function of one int parameter of another Program (from `Program::getCallReference()`), and of a closure of one int parameter that another Program created, given to the loop's function as a typed parameter; compare with `bench-funcref.q`'s `fr` and `cl` (qore#8208); `xlc`: a lent Program call, code restricted from external information calling a function of an unrestricted Program with `Program::callFunction()` (qore#7678, qore#8690); its loop is parsed at run time, so the aot modes run it in the runtime's mode, and the layouts of `cgmin.sh` move it only with the script and environment pads |
| `bench-module.q` | `mf` `ms` `xf` | loops of a user module loaded from its source (`bench/modules/CgRowMod.qm`): a loop of the module calling a function of the module and a static method of the module, the module code counterparts of `bench-func.q`'s `fc` and `sc`; a loop of the script calling a function of the module (qore#5719) |
| `bench-attest.q` | `cln` `crn` `clr` `clb` `crb` `cla` `ts` `tsa` `tm` `tma` `cra` | the capture sites and the call-reference and closure tag of the host attestation (qore#8257): closure and call reference creation and call with no restricted code in the process, a closure on the main thread with a restricted Program in the process, a closure and a call reference on a thread that is not known to be clean (tagged), a closure on a thread started from an attested chain, a ThreadPool task and an asynchronous I/O timer without and with an attestation, call reference creation and call after an attestation, where each call tests the reference's flag of an unclean origin (a base build without attestations runs the `a` rows without one) |
| `bench-poly.q` | `pc` `pt` `pr` | polymorphic method calls (qore#5578 step 5a): a call on a typed parameter whose objects cycle through a base class and 3 subclasses that override the method, a call on an expression receiver alternating between two subclasses, the same over two parameters of the loop's function (receivers that it holds for the whole invocation); in aot modes the overrides' bodies run inline behind a guard of the receiver's class |
| `bench-selfcall.q` | `pi` `ps` `pv` `rp` `rq` `ro` | unqualified self calls (qore#8359): a `private:internal` method called from its class's code on an object of its own class, the same on an object of a subclass (the call target check), a public method that the subclass doesn't override, found by name; calls of a reference to a `private:internal` method of self on an object of a subclass (qore#8371): with an argument that makes a call (the check before the arguments), with a plain argument, a new reference for each call with an argument that makes a call |
| `bench-internal.q` | `pi1` `pi2` `po` `pr` | objects with `private:internal` members (qore#6929): an object with one in one class, created and destroyed; with one in each of two classes of its hierarchy; an object without any (the control); a read of a `private:internal` member in a method |

A script that requires a module of `bench/modules` (`%requires <name>` for a `bench/modules/<name>.qm`, as
`bench-module.q` requires `CgRowMod`) runs with `QORE_MODULE_DIR` set to that directory alone: the module loads from its
source in the `ast`, `ir`, `jit` and `tiered` modes, and in the `aot` modes the build's `qcc` compiles it with the mode's
`-O<n>` into the run's temporary directory, once for all layouts, which change only the script (the module's own
allocations do not move with the layouts).  The other scripts run with the caller's `QORE_MODULE_DIR`, so that their
environment is unchanged.

A new bench script follows the same form, which `examples/test/runner/test_cgrows_tool.py` checks: its first line is
`%modern`; it defines `int sub f(int a)` (which the dead statements call); each loop function starts with
`int t = 0;` (at most once per line); it runs the loop that `ENV.L` names `ENV.N.toInt()` times (`switch (ENV.L)` with
a `case` per row); and its rows are added to the list above.  An existing script is never changed, so that its rows'
values stay comparable with those measured before; a changed loop is a new row.
