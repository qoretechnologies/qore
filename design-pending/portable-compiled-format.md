# A Portable Format for Compiled Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Deferred (David Nichols, 2026-12-24). Explored, not needed now, and it may never be built. This note keeps
the conclusions, so that the analysis does not have to be repeated. Facts and measurements are of develop
`d12a29e562`.

**Related:** [qore#8503](https://github.com/qoretechnologies/qore/issues/8503), a versioned ABI for native AOT code.

## The idea

One file with compiled Qore code that runs on every platform, as a Java class file does. AOT modules (`.qmod`) are
native code for one architecture and one build of Qore.

## Why it is deferred

Java needs bytecode because its virtual machine does not run source. Qore runs source on every platform, also on a
cluster with x86_64 and aarch64 nodes, and code that runs often reaches the JIT. Compared with source, a portable file
would add:

- **Faster loading.** Source costs about 4 times the instructions of a `.qmod` to load, net of startup: 3.80 G against
  0.94 G for DataProvider (0.90 s and 0.23 s of CPU time on a busy host). A portable form would be between the two.
- **Distribution without source text**, but the result decompiles easily.

It would not make long-running code faster, and compressed source is smaller than today's compressed AOT metadata
(0.83 MB against 4.2 MB for DataProvider). No current problem needs either benefit.

qore#8503 comes first: a stable native ABI, and rebuilding modules at installation, address a problem that exists,
which is that a change of libqore makes installed `.qmod` files stale.

## When to reopen it

- Loading interface code becomes a measured, significant part of the start of server processes on a cluster with mixed
  architectures.
- Someone must distribute modules without source for several architectures.

## Two different features

| | Build-bound format | Stable public format |
|---|---|---|
| Purpose | shared by nodes that run the same Qore build | distribution; readable by every later release |
| Content | today's IR | the AST after `parseInit`, serialized |
| Source | stays the master copy; the file is regenerated | not needed |
| Work | moderate: AOT files already hold the IR of functions | large: specification, linking rules, permanent test corpus |

**Why today's IR for the first.** `DEBUG_IR` and `materializeLazyAOTFunctionIR()` already write, read, verify and run
it. What is missing is a container and a loader without native code. Files must come only from trusted producers: the IR
contains reference counting, so a changed file can corrupt memory.

**Why the AST for the second.** Reading every released format forever would need a translator from every older IR,
each correct in every detail of ownership and cleanup. An old AST only needs its nodes built, after which the existing
lowering applies. The AST interpreter is also the semantic baseline of every execution mode. AOT expression slots
already serialize over 130 kinds of expression; statements are missing. It is not verified that every tree can be
encoded without loss after `parseInit`.

## Rules that either format needs

- **Constants that the module does not define are stored by name.** The parser replaces constants by their values, and
  some differ by platform: `EAGAIN` is 11 on Linux and 35 on macOS. `qore_runtime()` constants
  (`RuntimeConstantRefNode`) already work this way.
- **Conditions decided at compile time are recorded and checked at load:** defines that depend on the platform or the
  library, and the results of `%try-module`. In qlib, five files test the platform or `HAVE_*` options.
- **Types in a file are claims.** Sandboxed code may load such a file only if the loader ignores the recorded types and
  runs the normal parser checks again, which is possible with the AST and not with the IR.
