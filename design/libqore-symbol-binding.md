# libqore symbol binding (qore#7936)

## What is built

On Linux with GCC or Clang, `libqore` is linked with `-Wl,-Bsymbolic-functions`. It is a target link option of
`libqore` in `CMakeLists.txt`, checked with `check_cxx_source_compiles()`, and `QORE_DISABLE_SYMBOLIC_FUNCTIONS=ON`
turns it off. It is not used when jemalloc is linked into `libqore` (musl): see "The allocator on musl" below.

## Why

A function of an ELF shared library that has default visibility can be replaced at run time by another definition.
This is symbol interposition, through `LD_PRELOAD` or an earlier object in the lookup order that defines the same
symbol. Every call that `libqore` makes to one of its own exported out-of-line functions is therefore resolved at run
time and goes through the PLT (except for the `DLLEXPORT_BOUND` functions, see below). libqore has thousands of such call sites, among them:
- `QoreValue::QoreValue(AbstractQoreNode*)`
- `AbstractQoreNode::deref()`
- `QoreValue::discard()`
- `ValueHolder::~ValueHolder()`
- `qore_check_cancel()`
- `getProgram()`
- `QoreReferenceCounter::ROdereference()`

`-Bsymbolic-functions` makes the linker bind these calls to `libqore`'s own definitions, so they are direct calls.
`DLLEXPORT_BOUND` (protected visibility, qore#7006) does more for single functions: the compiler can also inline them.

Measured on develop 8b987443ee (Release, single compilation unit, GCC 15.2, x86_64, callgrind; instructions per
iteration, minimum of 5 layouts) with the call and map rows of the standard benchmarks:

|!mode|!instructions with the option, against without it
|AST|5.5% to 6.1% fewer
|IR|1.6% to 2.8% fewer
|JIT|3% to 4% fewer

## Not used: `-fno-semantic-interposition`

`-fno-semantic-interposition` would also let the compiler inline these functions, which it may not do while they can be
interposed. It is not used, because the inlining of about 90 small exported functions into
`QoreIRInterpreter::execute()` makes the frame of `execute()` 5088 bytes instead of 4320 (GCC 15.2, x86_64, Release),
over its budget of 4352 bytes in `tools/stack-usage-budgets.txt`. Every level of a recursion of IR code pays that
growth. It also makes the frames of `NormalMethodFunction::evalMethodTmpArgs()` and
`StaticMethodFunction::evalMethodTmpArgs()` 848 and 864 bytes, over their budget of 832 bytes. The measurements and
the alternatives that were tried are recorded in qore#7936.

## What it changes

**Interposition.** A function of `libqore` can no longer be interposed for `libqore`'s own callers. An `LD_PRELOAD`
library, a module or an embedding program that defines a function with the same symbol changes only the calls from
other objects. Interposing `libqore` internals is not a supported way of changing its behavior.

**Functions only.** `-Bsymbolic-functions` binds `libqore`'s calls of every function that it defines, including its
own out-of-line copies of inline and template functions. It does not bind data symbols, so `libqore` accesses its
exported variables through the GOT as before. Function-local static variables of inline functions are data symbols too, so they stay
shared between `libqore` and the modules.

**Addresses of functions.** The address of an exported function taken in `libqore` is `libqore`'s definition. That is
also the address that position-independent objects resolve unless they interpose the function: modules, AOT and JIT
code, PIE executables. An executable built without PIE that takes the address of a `libqore` function gets the address
of its own PLT entry, which `libqore`'s own references no longer resolve to, so the two addresses differ. Nothing in the
tree compares such addresses across the library boundary.

**The AOT identity is not changed.** The option is a target link option of `libqore` and not part of
`CMAKE_CXX_FLAGS` (`qcc-format-config.txt`).

## The allocator on musl

On musl, jemalloc is linked into `libqore`, which then defines and exports `malloc()`, `free()` and the other allocation
functions (see the comment of `QORE_DISABLE_JEMALLOC` in `CMakeLists.txt`).

When `libqore` is loaded with `dlopen()`, as the Python module's `qoreloader` and the JVM (through the jni module) do,
musl's libc is earlier in the lookup order. Its allocator is the process's, and `libqore`'s own calls use it too.
`-Bsymbolic-functions` would bind `libqore`'s calls to its own jemalloc, while the rest of the process (`strdup()`,
`realpath()`, the C++ runtime) kept musl's allocator. Memory allocated by one and freed by the other would corrupt the
heap, so the option is not used in a build with jemalloc.

## Checks with modules

module-jni (the JVM loading `libqore`, and `libqore` calling into the JVM) and module-python (its embedding tests
through `qoreloader`, and its tests) were checked with this option and `-fno-semantic-interposition` together, not with
this option alone. Their suites pass with and without the two options.

With module-jni, the bindings of every object other than `libqore` were unchanged. The only interposition that changed
is that `libqore` uses its own copies of the C++ standard library template instantiations that the executable used to
supply. That change is the linker's, so it comes from `-Bsymbolic-functions`; the compiler could already inline the
instantiations, which have vague linkage. The result for this option alone is reasoned from that run: it changes a
subset of what the two options changed.

## Platforms

ELF on Linux only (glibc and musl, but not with jemalloc).
- On Mach-O, the static linker binds a dynamic library's references to its own symbols when the library is linked,
  unless it is linked with `-interposable`.
- The Windows DLL model exports differently.
- Other ELF systems (FreeBSD and the like) are not tested with the option and do not get it.
