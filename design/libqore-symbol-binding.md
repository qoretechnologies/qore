# libqore symbol binding (qore#7936)

## What is built

On Linux with GCC or Clang:
- `libqore` is linked with `-Wl,-Bsymbolic-functions`. It is a target link option of `libqore` in `CMakeLists.txt`,
  checked with `check_cxx_source_compiles()`, and `QORE_DISABLE_SYMBOLIC_FUNCTIONS=ON` turns it off. It is not used
  when jemalloc is linked into `libqore` (musl): see "The allocator on musl" below.
- Where `-Bsymbolic-functions` is used, the C++ sources of `libqore` are compiled with `-fno-semantic-interposition`
  (a target compile option, checked with `check_cxx_compiler_flag()`), except `lib/QoreIRInterpreter.cpp`, which keeps
  `-fsemantic-interposition` (a source option, which comes after the target's on the command line): see
  "`QoreIRInterpreter.cpp`" below.

`lib/QoreIRInterpreter.cpp` is compiled as a translation unit of its own in every build: it is not in the single
compilation unit (`LIBQORE_EXTRA_SRC` in `CMakeLists.txt`) or in its call-path unit (`QORE_SCU_CALL_PATH_FILES` in
`cmake/QoreScuChunks.cmake`), so with GCC its code is the same with and without the options, and in the single-unit
and the separate-unit builds. Clang, whose default already inlines exported functions that may be interposed,
inlines less in it with `-fsemantic-interposition` than in a build without the options, which leaves it its default.

## Why

A function of an ELF shared library that has default visibility can be replaced at run time by another definition.
This is symbol interposition, through `LD_PRELOAD` or an earlier object in the lookup order that defines the same
symbol. Every call that `libqore` makes to one of its own exported out-of-line functions is therefore resolved at run
time and goes through the PLT (except for the `DLLEXPORT_BOUND` functions, see below), and the compiler may not inline
it. libqore has thousands of such call sites, among them:
- `QoreValue::QoreValue(AbstractQoreNode*)`
- `AbstractQoreNode::deref()`
- `QoreValue::discard()`
- `ValueHolder::~ValueHolder()`
- `qore_check_cancel()`
- `getProgram()`
- `QoreReferenceCounter::ROdereference()`

`-Bsymbolic-functions` makes the linker bind these calls to `libqore`'s own definitions, so they are direct calls.
`-fno-semantic-interposition` lets the compiler assume that the functions are not interposed, so that it can also
inline them. It is used only with `-Bsymbolic-functions`, which binds the calls that it would inline: without it, a
call that is not inlined could still be interposed while an inlined copy could not. `DLLEXPORT_BOUND` (protected
visibility on ELF, qore#7006) gives both to single functions in every build.

Measured on develop 8b987443ee (Release, single compilation unit, GCC 15.2, x86_64, callgrind; instructions per
iteration, minimum of 5 layouts) with the call and map rows of the standard benchmarks, `-Bsymbolic-functions` alone
against neither option:

|!mode|!instructions with the option, against without it
|AST|5.5% to 6.1% fewer
|IR|1.6% to 2.8% fewer
|JIT|3% to 4% fewer

`-fno-semantic-interposition` (with `QoreIRInterpreter.cpp` apart), against `-Bsymbolic-functions` alone, on develop
62193d16f1 (same measurement, rows fc, sc, m, fs, mp and mm):

|!row|!AST|!IR|!JIT
|fc|9952 -> 8480 (-14.8%)|2784 -> 2637 (-5.3%)|168 -> 154 (-8.3%)
|sc|9908 -> 8424 (-15.0%)|7491 -> 7113 (-5.0%)|2631 -> 2529 (-3.9%)
|m|11411 -> 9636 (-15.6%)|8929 -> 8426 (-5.6%)|3271 -> 3097 (-5.3%)
|fs|11610 -> 9792 (-15.7%)|8224 -> 7727 (-6.0%)|3130 -> 2953 (-5.7%)
|mp|17322 -> 14443 (-16.6%)|13522 -> 12635 (-6.6%)|1605 -> 1354 (-15.6%)
|mm|43540 -> 36709 (-15.7%)|38410 -> 36006 (-6.3%)|16069 -> 15070 (-6.2%)

## `QoreIRInterpreter.cpp`

`QoreIRInterpreter::execute()` runs IR code: its frame is on the stack at every level of a recursion of IR code, and
it is the largest frame of the per-call path (budget 4352 bytes in `tools/stack-usage-budgets.txt`). With
`-fno-semantic-interposition`, GCC inlines about 90 more small exported functions into it (`ValueHolder::~ValueHolder()`
at 79 sites, `QoreValue::refSelf()` at 76, the `QoreValue` constructors, `hasNode()`, `QoreListNode::size()`, ...), and
gives about 70 more 8-byte `QoreValue` temporaries a stack slot each: its frame was 5088 bytes instead of 4320 (GCC
15.2, x86_64, Release). `optimize("conserve-stack")` and `optimize("no-inline-small-functions")` on `execute()` and
`noinline` on the larger new inlinees did not bring it back. The flag decides whether a function may be inlined where
it is defined, not where it is called, so the file is compiled with `-fsemantic-interposition`; as a source option it
can only apply to a translation unit of its own.

Two things that the single compilation unit gave `execute()` are kept in its own unit, or its frame grows by 368
bytes (4640 instead of 4272 bytes on develop 62193d16f1, GCC 15.2, x86_64, Release):
- **The bodies of `QoreValue::getType()`, `isNothing()` and `isNull()`.** These are `DLLEXPORT_BOUND`: libqore's calls
  of them bind to its own definitions, so the compiler inlines them where it sees their bodies, which only the single
  compilation unit gave every source. A call that is not inlined gets the address of its `QoreValue`, which then needs
  a stack slot: `execute()` called `getType()` out of line at 107 sites and `isNothing()` at 10. The bodies are in
  `include/qore/intern/QoreValueBound.h`: `lib/QoreValue.cpp` includes it with `QORE_VALUE_BOUND_DEFINE` for the
  exported definitions, and `QoreIRInterpreter.cpp` includes it for the same bodies with GNU inline semantics (`extern
  inline __attribute__((gnu_inline))`: used for inlining only, no definition is emitted), so the two cannot differ.
  `getType()`'s out-of-line helper for an enum value, `qore_enum_value_type()`, is a static function there, so that
  each source sees its body too: a source that does not see it must assume that the address of the value escapes at
  each inlined `getType()` (128 bytes of `execute()`'s frame).
- **No recursive inlining of an enum value's base.** `QoreValue::get<QoreObject>()` follows an enum value to its
  base value with an out-of-line `getEnumBaseValue()` and a recursive `get<QoreObject>()`. In its own unit, GCC
  inlined that recursion three levels deep at the copies of `IRLocalSlotCache::set()` inlined in `execute()`, each
  level with the `QoreValue` (`base`) whose address it passes in a stack slot of its own (24 slots); in the single
  compilation unit, `execute()` has no call of `getEnumBaseValue()`. The marking of an object stored in an object
  local, which needs it, is out of line (`IRLocalSlotCache::setRealReference()`); in `QoreIRInterpreter.cpp`, the
  call of `qore_object_private::setRealReference()` that it wraps is out of line anyway.

GCC's stack partitions of `execute()` (`-fdump-rtl-expand-details`) show both: 102 partitions of 3109 bytes in the
single compilation unit, 148 of 3533 bytes in its own unit before the two changes (24 more for `base`, 7 more for
values named `v`, such as the argument of `set()`, whose type `getType()` tested out of line, and about 14 more for
the temporaries of other out-of-line `getType()` calls). With them, its frame is 4272 bytes, as in the single
compilation unit, and every function of `tools/stack-usage-budgets.txt` is within its budget. The closest to theirs
are the two `evalMethodTmpArgs()`, at 832 of 832 bytes as on develop: with `QoreIRInterpreter.cpp` in the single
compilation unit, `-fno-semantic-interposition` made them 848 and 864 bytes; with it apart, they are within their
budget with and without the two changes. The bytes per level of `recursion-frame-budget.qtest`'s recursions change by
at most 37 (IR function recursion: 5090 instead of 5053 bytes, budget 5127). The budgets of
other targets (aarch64, musl) were not measured with these changes: they are calibrated with GCC 15.2.

`lib/QoreIRInterpreterGivenArgs.cpp` includes `QoreIRInterpreter.cpp` for the calls that give their temporary
arguments (qore#5882), but not `execute()`, and is compiled with `-fno-semantic-interposition` like the rest of
`libqore`.

## What it changes

**Interposition.** A function of `libqore` can no longer be interposed for `libqore`'s own callers: the linker binds
the calls (`-Bsymbolic-functions`), and the compiler inlines some of them (`-fno-semantic-interposition`). An
`LD_PRELOAD` library, a module or an embedding program that defines a function with the same symbol changes only the
calls from other objects. Interposing `libqore` internals is not a supported way of changing its behavior.

Nothing in the tree, in the application checked or in the module repositories interposes a function of `libqore` for `libqore`'s own
calls (checked on 2026-12-02):
- The ELF objects of the installed Qore (the `qore`, `qcc` and `qr` executables, the 726 binary modules under the
  module directories, the module repositories' among them, and the other libraries in its library directories) and
  the 67 ELF objects of an application build: none exports a function (a strong definition) that `libqore` exports too, except
  `libnghttp3` and Node.js's `libnode` (for the JavaScript module), which export functions of nghttp3 and c-ares. Those
  are C libraries that `libqore` links statically; the compiler options of `libqore` do not apply to them (they are
  targets of their own), and `-Bsymbolic-functions` binds `libqore`'s calls of them.
- The sources of `lib/`, `modules/`, `include/`, `examples/`, the module repositories (`module-*`) and the application, for
  `RTLD_NEXT`, `LD_PRELOAD`, `RTLD_DEEPBIND` and `DYLD_INSERT_LIBRARIES`: the interposers are test fixtures of libc
  functions (signals, processes, `fopen()`, `waitpid()`), of ODBC driver functions (module-odbc), the allocation
  tracking of `lib/AllocTracking.cpp` (`malloc()`), and module-openldap's `RTLD_DEEPBIND` for `libldap`. One
  interposes a function of `libqore`: `examples/test/ir/aot_retained_metadata_host.cpp` defines
  `qore_aot_script_register_v2()` for the calls of the AOT object that it links, calls from another object, which do
  not change; `libqore`'s own call of it, from `qore_aot_script_register()`, was bound by `-Bsymbolic-functions`
  already.
- valgrind and the sanitizers interpose functions of libc (allocation, threads), not of `libqore`.

**Functions, and vtables.** `-Bsymbolic-functions` binds `libqore`'s calls of every function that it defines,
including its own out-of-line copies of inline and template functions. It does not bind data symbols, so `libqore`
accesses its exported variables through the GOT as before. Function-local static variables of inline functions are
data symbols too, so they stay shared between `libqore` and the modules. With `-fno-semantic-interposition`, GCC
addresses seven of `libqore`'s own vtables directly instead of through the GOT (a GOT entry each fewer); a copy
of a vtable that an executable built without PIE makes with a copy relocation has the same contents, so this changes
no behavior.

**Addresses of functions.** The address of an exported function taken in `libqore` is `libqore`'s definition. That is
also the address that position-independent objects resolve unless they interpose the function: modules, AOT and JIT
code, PIE executables. An executable built without PIE that takes the address of a `libqore` function gets the address
of its own PLT entry, which `libqore`'s own references no longer resolve to, so the two addresses differ. Nothing in the
tree compares such addresses across the library boundary.

**The AOT identity is not changed.** Both options are target options of `libqore` and not part of `CMAKE_CXX_FLAGS`
(`qcc-format-config.txt` is the same with and without them).

**Build time and size.** Measured on develop 62193d16f1 and on this change (Release, GCC 15.2, x86_64, each object
compiled alone on an idle 32-core machine):

|!what|!develop|!with both options
|single compilation unit object|10:01 (596 s CPU), 12.6 GB peak memory|10:14 (608 s CPU), 12.6 GB peak memory
|`QoreIRInterpreter.cpp` object|(in the single compilation unit)|0:38 (37 s CPU), 2.0 GB peak memory
|`libqore.so`|37,954,776 bytes (text 31,214,947)|39,008,928 bytes (text 31,985,866)

The single compilation unit object, the longest step of a build, takes about 13 seconds more although it no longer
holds `QoreIRInterpreter.cpp`; that file compiles beside it in a parallel build (with
`SINGLE_COMPILATION_UNIT_SPLIT`, beside its two parts, which compile one after the other), adding its 2 GB to the peak
memory of the build as the other sources outside the single compilation unit do. The library is 1.05 MB (2.8%)
larger, from the inlined copies of the exported functions.

## Optional system jemalloc on glibc Linux

Configure with `-DQORE_GLIBC_SYSTEM_JEMALLOC=ON` to link the installed shared jemalloc into
`qore` and `qcc`. The default is OFF. An enabled build needs the shared library at configure time
and the matching runtime package wherever the programs run. Leave this option OFF to use system malloc
for Valgrind, ASan and TSan. The musl build has its own allocator settings.

The two programs load jemalloc before libc at startup. Its initial-exec TLS is then part of the initial
TLS allocation. The dependency does not propagate to libqore, programs built by qcc, or Python and Java
hosts that open libqore later. Within each CLI process, libraries including libstdc++ and binary modules
must agree on the allocation functions for objects exchanged between them. Do not mix the option with
another allocator in `LD_PRELOAD`. A signal handler library such as libjsig may still be preloaded.
The system package determines jemalloc's defaults, including how long it retains address space.

With an interposed allocator, Qore declines `RTLD_DEEPBIND` to avoid freeing an allocation through
a different allocator. The protobuf module then refuses conflicting protobuf libraries with
`PROTOBUF-LIBRARY-CONFLICT`. Keep the option OFF when using modules that require this isolation.
The module isolation tests exercise both the interpreter and separate host executables. Only the
interpreter's expected behavior changes. The protobuf conflict test checks for the refusal directly
and omits the redundant preload of a second allocator.

## The allocator on musl

On musl, jemalloc is linked into `libqore`, which then defines and exports `malloc()`, `free()` and the other allocation
functions (see the comment of `QORE_DISABLE_JEMALLOC` in `CMakeLists.txt`).

When `libqore` is loaded with `dlopen()`, as the Python module's `qoreloader` and the JVM (through the jni module) do,
musl's libc is earlier in the lookup order. Its allocator is the process's, and `libqore`'s own calls use it too.
`-Bsymbolic-functions` would bind `libqore`'s calls to its own jemalloc, while the rest of the process (`strdup()`,
`realpath()`, the C++ runtime) kept musl's allocator. Memory allocated by one and freed by the other would corrupt the
heap, so the option is not used in a build with jemalloc, and neither is `-fno-semantic-interposition`.

jemalloc is configured with `--with-malloc-conf=retain:false`. Its default on 64-bit Linux, `opt.retain`, keeps the
address space of the memory that it has released and never gives it back to the kernel, and a request larger than any
free run of it maps new address space. The buffer of a read that grows by doubling therefore left the address space of
each of its sizes reserved: the address space of a failed HTTP body read stayed in the process, and in a process whose
address space was limited the next reads found none (qore#9058,
`examples/test/qore/classes/Socket/SocketRecvGrowFailureAddressSpace.qtest`). With `retain:false` the address space
returns to the kernel once the memory has decayed; the `MALLOC_CONF` environment variable still overrides it.

## Checks with modules

module-jni (the JVM loading `libqore`, and `libqore` calling into the JVM) and module-python (its embedding tests
through `qoreloader`, and its tests) were checked with both options applied to all of `libqore`, `QoreIRInterpreter.cpp`
included. Their suites pass with and without them.

With module-jni, the bindings of every object other than `libqore` were unchanged. The only interposition that changed
is that `libqore` uses its own copies of the C++ standard library template instantiations that the executable used to
supply. That change is the linker's, so it comes from `-Bsymbolic-functions`; the compiler could already inline the
instantiations, which have vague linkage.

## Binary modules (qore#9078)

Every binary module built with `QORE_BINARY_MODULE_INTERN2` in `cmake/QoreMacros.cmake` (the in-tree modules, and
external modules built with the installed macros) is linked with `-Wl,-Bsymbolic-functions` on Linux with GCC or
Clang, checked with `check_cxx_source_compiles()` (cached as `QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS`). Configuring
with `-DQORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS=0` links the modules without it (the check runs only when the variable
is not defined). The setting is kept in the cache (`-U QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS` runs the check again),
and an external module, which has a cache of its own, needs it on its own configuration. The option is a link option
of each module: an external module built and installed with older macros keeps binding its calls of the template
instances that it exports to the first definitions in the global scope until it is rebuilt with the current macros.

A module defines and exports the instances of the C++ standard library templates that it uses, such as those of
`std::regex`: the libstdc++ headers give the `std` namespace default visibility, so `-fvisibility=hidden` does not hide
them. A module is loaded after the libraries that `qore` depends on, which come first in the global lookup scope, so
without the option the module's calls of those instances are bound at run time to the first definition there. libLLVM,
which `libqore` links for the JIT, is built with `-fno-exceptions` and has instances of `std::regex` whose errors call
`abort()` instead of throwing. jsoncons in the json module compiles the `pattern` of a schema with `std::regex`, so an
invalid pattern ended the process instead of raising `JSON-SCHEMA-ERROR`
(`examples/test/modules/json/JsonSchemaInvalidPattern.qtest`).

`-Bsymbolic-functions` binds calls only: a module's references to data, among them the virtual tables through which
its virtual calls go, can still resolve to another object's copy (the new json module's `std::regex` objects use
libLLVM's virtual table of `std::_Sp_counted_ptr_inplace` for their automaton). The virtual functions that this
reaches in libLLVM today do not throw; a virtual function that throws, of a template class instance that libLLVM also
has, would still end the process there.

The bug was latent while `libqore` itself used `std::regex` (in `lib/QoreURL.cpp`): its instances, built with
exceptions, came before libLLVM's in the lookup order and served the modules' calls. Removing that use exposed it.

The other objects do not need the option:
- `libqore` is linked with `-Bsymbolic-functions` (above); where it is not (musl with jemalloc, or
  `QORE_DISABLE_SYMBOLIC_FUNCTIONS=ON`) its own definitions are
  still found before those of the libraries that it depends on, which are later in the lookup order.
- The `qore` executable binds its calls of its own functions when it is linked.
- AOT modules built by `qcc` are linked with a version script that exports only their entry points, so their other
  symbols are local, and they contain no instances of C++ templates.

## Platforms

ELF on Linux only (glibc and musl; `libqore` not with jemalloc, the binary modules also with it).
- On Mach-O, the static linker binds a dynamic library's references to its own non-weak symbols when the library is
  linked, unless it is linked with `-interposable`. dyld still coalesces exported weak definitions, such as the
  instances of C++ templates, across images, so the binary modules would be exposed in the same way if libLLVM
  exported instances that the modules use and that throw. libc++ marks most functions of its templates hidden
  (`_LIBCPP_HIDE_FROM_ABI`), and the macOS libLLVM that `libqore` links (MacPorts LLVM 22, checked with `nm -gU`)
  exports no `std::regex` symbols, so the modules' calls of their `std::regex` instances are not bound to libLLVM's.
  Nor does it export a weak definition of a libc++ function: its weak exports whose names mention `std::__1` (127 with
  MacPorts LLVM 21 and 22, `nm -gU -m`) are instances of LLVM's own templates, their type information and virtual
  tables, with libc++ types in their signatures (`llvm::IntervalMap<..., std::__1::monostate, ...>`, for example),
  and two empty tag constants, `std::__1::piecewise_construct` and `std::__1::nullopt`.  A module defines none of
  LLVM's instances, so dyld has none of a module's copies to choose them over.
- The Windows DLL model exports differently.
- Other ELF systems (FreeBSD and the like) are not tested with the options and do not get them.
