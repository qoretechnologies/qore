# Module Restrictions and Module Parse Option Masks

Copyright (C) 2026 Qore Technologies, s.r.o.

## Rules

- A **library module** (a user module whose file is in a directory of the process-wide module path,
  `QoreModuleManager::isTrustedModulePath()`, not loaded into a container of code that is not trusted, and either
  found by the module search there, given by a path that leads to the file that the search loads for the name, or
  given by any path there by code that is not restricted: `qore_module_load_has_own_options()`, decided before the
  module initialization barrier hides the loader; see "A module given by its path") is
  parsed and initialized with its **own**
  options: it inherits nothing from the Program that loads it except `PO_ENABLE_DEBUG` (from a loader that may
  control the process), neither the loader's restrictions nor its explicitly-allowed options, nor the restrictions
  that the code of an AOT module gave it at its directive (`get_masked_module_parse_options()`; qore#6874).  It is
  therefore the same module whichever Program loads it first.  The modules that it requires inherit from its own
  Program, so neither do they get the loader's restrictions: a source dependency is loaded with the library module's
  Program; an AOT module's dependencies are loaded before its initialization with the loader as the `Program` given
  for the module search path, so their loads are marked (`QoreLibraryAOTDependencyHelper`,
  `qore_module_load_is_library_aot_dependency()`) and do not inherit from it; and `QoreLibraryModuleLoadScope` clears
  the AOT directive restrictions (`qore_module_dependency_restrictions`) of an enclosing load for the library module's
  own loads.  The loader's restrictions apply to its own code: its calls of the module's members that declare a
  functional domain are refused when parsed and when resolved at run time (`design/user-functional-domains.md`), and a
  sandboxed caller's restrictions are composed into module code at run time (below).  A library module's public
  members that hand a restricted capability to their caller declare the domain or check the caller (qore#6954).  A
  module parse option mask still adds restrictions to a library module.
- Any other user module (source `.qm` or AOT `.qmod`: loaded by a path outside the module path, found in a directory
  that a Program added, loaded into a Program container that the API provides (`loadApplyTo*UserModule()`,
  `loadUserModuleWithProgram()`: `get_masked_module_parse_options()` with a `target`; for a module that a library
  module requires, the loading Program is the library module's),
  or loaded into a container of code that is not trusted) inherits the restrictions of the Program that loads it
  **first**, and is refused by it if its code uses functionality those restrictions forbid. The two forms of a module
  are loaded under the same conditions.
- A module that is already loaded is **not** checked against the restrictions of a Program that imports it: it is a
  capability that the host gave the Program. Module code (functions, methods and closures alike) runs in the module's
  Program with its own options, and only the sandbox governs it at run time: the restrictions of a sandboxed caller
  are part of its sandbox and are composed into module code at the module-call boundary
  (`qore_get_module_call_runtime_po_override()` in `lib/Function.cpp`; `doxygen/lang/120_modules.dox.tmpl`, "Module
  Code at Run Time"). Qore's own tests rely on unchecked imports (a `PO_NO_THREAD_CLASSES` Program importing
  `QUnit`, a `PO_NO_FILESYSTEM` Program importing `Util`).
- Restrictions of parse options alone are therefore **not a run-time boundary** for module code: whether a Program
  restricted only by parse options gets a module depends on whether another Program loaded it first, and once it has
  it, it can use all the functionality the module's code uses, including names the module resolves at run time on
  its behalf. A host that runs code that must not reach functionality through modules gives its Program a
  `SandboxManager` (which makes its restrictions apply to module code as well) or `PO_NO_MODULES`.
- A `thread_local` declaration in a user module (`PO_IN_MODULE`) is not refused by `PO_NO_THREAD_CONTROL`
  (`qore_ns_private::checkGlobalVarDecl()`): thread-local storage is not thread control. In user code it still is.

## A module given by its path

`QoreModuleManager::isLibraryModuleLoad()` decides whether a file in a directory of the process-wide module path that
code names by its path is library code:

| File | Sandboxed code | Other restricted or governed code | Trusted code |
|---|---|---|---|
| the one that the search loads for the name (`isSearchedModulePath()`) | library module, own options | library module, own options | library module, own options |
| any other | that code's own choice | library module, the restrictions of the loader | library module, own options; the restrictions of the target if it loads the file into a Program that a sandbox governs |

- The search's file is the one that `findTrustedModule()` finds as the search does.  If that is an AOT module, the
  source in the same directory of the module path, which the search loads when the AOT module cannot be used, is the
  same module; a source in another directory is another file, although the search can fall back to it by the module's
  name.  The AOT module's optional-module variant is the same module when the loader loads it in place of it.  Links
  and `..` are resolved on both sides, and the resolved path is the one that is loaded.
- Sandboxed code is code that `qore_caller_is_restricted()` reports; a state that cannot be told counts as sandboxed.
  Code that a sandbox that trusts it governs, and code that only parse options restrict, are not sandboxed.
- The code that gives the path is asked (`qore_module_path_chooser_is_restricted()`): trusted code that loads a module
  into a sandboxed Program chose the path itself, while a path in a parse directive is given by the Program that the
  directive is in.  In a directive of a Program with functional-domain restrictions that other code parses, any other
  file is that Program's choice too (qore#7908).
  Trusted code that sandboxed code called counts as sandboxed here, as elsewhere: a file that it names by a path in
  such a call is the sandboxed code's choice.
- A file that is a code's own choice has the restrictions of that code, is refused the name of a library module (the
  error of a call says to load the module by its name or to give the file another name; that of a parse directive names
  the module that has the name), and with a name of its own only that
  code can use it.  When sandboxed code loads it with a call, it is still read as a file of the module path: its source
  and its resources are read as those of a library module are, without the file-system policy of the code.  A file that
  a directive of a restricted Program names is read with that policy.

The initialization of a library module can still depend on who loads it first:

- a mask, and a container or a restricted Program that the host itself chose for a module that is not library code, add
  their restrictions;
- a module that sandboxed code chose under a name that the host has only in a directory of its own Program is refused to
  the host, as module names are process-wide;
- the few functions that look at the loader while a library module is initialized refuse it for restricted loaders:
  the re-export of a class or a hashdecl, an unknown character encoding, and the load of a module that is not library
  code (`qore_caller_is_restricted_or_untrusted()`).

## First load: source and AOT

| Source module | AOT module |
|---|---|
| the module Program inherits the loader's restrictions, unless it is library code (`get_masked_module_parse_options()`, `lib/ModuleManager.cpp`) and the parser refuses code that conflicts with them | the image's `FUNCTIONAL_DOMAIN` section (the compiling Program's `aot_used_dom`) is compared with the inherited restrictions (`qore_aot_module_init_impl()`, `lib/QoreAOTRuntime.cpp`) |

### Reporting a refused AOT module

The loader treats a refused AOT module like any AOT module that cannot be loaded: if the module's source is found
(beside an explicitly given `.qmod`, or anywhere in the module path for a module found by name), the source module is
loaded instead, and the source decides, as if there were no AOT module.  What loads is therefore what loads without
the AOT module; only the report differs (`lib/ModuleManager.cpp`):

- **the source fails as well** (normally, as it uses the refused functionality too): the exception of the source
  module is followed in the same exception chain by the refusal of the AOT module (`next` in the exception hash),
  with the note `(the binary module was not loaded; source module '<path>' was tried instead)`
  (`qore_raise_binary_module_source_fallback_error()`), whatever the API and the warning mask, so that the caller
  sees both why the image was not used and why the source failed;
- **the source loads** (the AOT module and its source differ, as for an AOT module out of date with a source that no
  longer uses the functionality): the refusal is reported as a `BINARY-MODULE-SOURCE-FALLBACK` warning through
  the loader's warning path (`qore_report_module_load_warning()`); with a warning mask of 0 no warning is issued;
- **no source is found**: the refusal is the exception of the load.

An AOT module of a build tree that is out of date with its sources (see `design/aot-linked-module-sources.md`) is
not tried at all; if its source fails, `AOT-MODULE-STALE` ("... is out of date: its source '...' has changed since
it was compiled; rebuild the AOT module") follows the source error in the same way.

The refusal has the error code `AOT-MODULE-RESTRICTED`.  `qore_aot_module_init_v3()` returns only the description of
an error to the init adapter that qcc generates in every module, which raises it with `qore_aot_raise_init_error()`
in the same thread; the refusal records its description and code in the thread-local `QoreAOTModuleInitError`, so
that `qore_aot_raise_init_error()` raises it with its code without a change to the generated code (other init errors
stay `MODULE-LOAD-ERROR`).

The warning path of the loader's own warnings (`BINARY-MODULE-SOURCE-FALLBACK`, also for an out-of-date AOT
module of a build tree, `BINARY-MODULE-STALE`, and `MODULE-CHILD-FAILED` and `MODULE-CHILD-SKIPPED` for child modules
declared with `%try-child-module`):

| Load | Warning |
|---|---|
| a `*Warn()` API (`Program::loadModuleWarn()`, `load_module_warn()`, `Program::loadApplyToUserModuleWarn()`, ...) | returned to the caller |
| `%requires` or `%try-module` in code parsed with a warning mask (`Program::parse()`, the `qore` command line) | a parse warning of that parse action, at the directive, returned by `Program::parse()` and written by `qore` with the other warnings |
| `%requires` or `%try-module` in the source of a user module | decided by the load of that user module (its parse action's warnings are errors, and its warning mask can be the module's own, set by `%modern`) |
| an API without a warning sink (`Program::loadModule()`, `load_module()`, ...) | stderr |
| any of these with a warning mask of 0 (the default of `Program::parse()`) | not issued |

The frames that decide are kept in a thread-local chain (`QoreModuleLoadWarningFrame`): a run-time API load pushes
its caller's warning sink and mask, a parse directive pushes the Program being parsed.  `BINARY-MODULE-STALE`,
`MODULE-CHILD-FAILED` and the out-of-date warning are issued even with a warning mask of 0 (on stderr if no frame
can receive them), as the code that runs is not the code the caller would expect; a source module loaded instead of
a refused AOT module is the module, so its warning follows the mask, as documented for the warning masks of the module loading and parse APIs.
The test harness (`examples/test/LoaderWarnings.qm`) recognizes the warnings in both of the forms that `qore` writes
(`warning: ...` on stderr, and a parse warning with its location line).

`aot_used_dom` is filled by `qore_program_private::parseAddDomain()`, which every parse-time restriction check goes
through: builtin functions, methods and classes, and, through `parse_check_restriction()` (`lib/thread.cpp`), the
checks of the code itself: `background`, `thread_exit`, backquotes, definitions of functions, classes, constants and
namespaces, `new`, `%include` and the other filesystem directives, module path directives and summarize. Before,
those were checked with `parse_check_parse_option()`, which records nothing, so an AOT module was loaded by Programs
that refused its source.

### The functional domain of a Program

`parseAddDomain()` records a restricting domain in the Program's functional domain (`dom`) only when the Program's
own restrictions refuse it (since 899a44f110, Qore 0.8.12; before, every use was recorded). `dom` was only used by the
import check of `QoreUserModule::addToProgramImpl()`, which therefore never refused a module; that inert check has been
removed rather than restored, because restoring it refused imports that Qore relies on (see Rules).

With nothing reading it, the Program's functional domain (`dom`, and `pend_dom`, the domains of a parse that its
commit added to it) and its accessors (`getDomain()`, `runtimeAddDomain()`) were removed (issue #6178): they were not
synchronized, so a runtime user would have raced with the commits.  `parseAddDomain()` now only returns the domains
that the Program's restrictions refuse, and records every domain that the code uses in `aot_used_dom` for AOT images.

## Module parse option masks

A mask (`QoreModuleParseOptionMask`, `include/qore/intern/ModuleInfo.h`) has `strip` and `add` sets of restrictions:
a masked module inherits `(inherited & ~strip) | add`. Only restrictions can be masked
(`QoreModuleParseOptionMask::maskable()`, public as `ModuleManager::getMaskableParseOptions()`): explicitly-allowed
(positive), language (free) and style options and the options every user module has are refused with
`MODULE-PARSE-OPTION-MASK-ERROR`, as is an option in both sets of one mask. When masks are combined, an option added by
one is not stripped.

| Mask | Set by | Applies to |
|---|---|---|
| process mask | `set_module_parse_option_mask()`, `ModuleManager::setModuleParseOptionMask()` | every user module loaded afterwards (replaces the previous one) |
| load mask | `load_module_masked()`, `ModuleManager::runTimeLoadModuleMasked()` | the module and every module loaded while it is loaded, in this thread (`thread_load_po_mask`), and the module if it was loaded already |
| module mask | recorded on the module at load (process mask + load mask); `add_module_parse_option_mask()`, `ModuleManager::addModuleParseOptionMask()` | adding a mask also strips/adds the restrictions on the module Program's parse options, with which its code runs (stripped restrictions are not restored later) |

### Privilege

The Qore functions carry the `PROCESS` and `MODULES` functional domains, so code with `PO_NO_PROCESS_CONTROL` (or
`PO_NO_MODULES`) cannot call them, and they refuse a caller governed by a `SandboxManager`
(`qore_find_thread_sandbox_manager_ref()`, which includes managers inherited by threads). The C++ API is not
restricted.

### Use

Code that may not use a functionality loads a trusted module that uses it internally when the module is loaded with a
mask that strips the restriction, for example `PO_NO_THREAD_CONTROL | PO_NO_THREAD_CLASSES` for a module that uses
threads.

## Tests

`examples/test/ir/ModuleParseOptionMask.qtest` runs every case with the source modules and with AOT modules compiled
with `--compile-module`, in every execution mode, against the output of the source modules with the AST interpreter.
`examples/test/ir/AOTModuleRestrictedFallback.qtest` checks the reports of a refused AOT module with every loading API
and warning mask, with a source that fails and with one that loads.
