# Optional-Module Variants of AOT Modules

Copyright (C) 2026 Qore Technologies, s.r.o.

A module that requests a module with `%try-module` takes one of two branches at parse time: with the module
(`%try-module xml` succeeds) or without it (`%define NoXml`, then `%ifdef`/`%ifndef NoXml`).  The branches change
declarations, not only calls: constant tables, mime-type maps, deserializer hashes.  An AOT `.qmod` contains the
branch that its compile took.

- A `.qmod` compiled **without** the module records the failed request in its module metadata
  (`unavailable_optional_modules`), and the loader refuses it as out of date (`AOT-MODULE-STALE`) once the module can
  be loaded: the source is loaded instead (qore#6145).
- A `.qmod` compiled **with** the module references its symbols, and cannot be loaded without it: its load fails
  (`requires module 'xml', which could not be loaded`), and the loader parses the module's source instead, with the
  `BINARY-MODULE-SOURCE-FALLBACK` warning (qore#7004).  That costs every process that loads the module the parse of
  its whole source.

An **optional-module variant** of a module (qore#7005) is the module compiled without a set of the modules that it
requests with `%try-module`, beside its `.qmod`:

    <module>.without-<name>[-<name>...].qmod

with the names sorted, for example `DataProvider.without-xml.qmod` or `Two.without-Opt-Opt2.qmod`.

## Compiling a variant

`qcc --without-module=<name>` (repeatable) makes the named modules unavailable for the whole compile
(`qore_aot_set_unavailable_modules()`, checked by `QoreModuleManager::loadModuleIntern()`): a request for one of them
fails as for a module that is not installed, whatever the module path holds.  So:

- the module's own `%try-module` requests for them fail, its code takes the branch without them, and the artifact
  records them in `unavailable_optional_modules`, exactly as an artifact compiled on a system without them;
- every module that the compile loads is resolved without them too: a dependency whose `.qmod` was compiled with one
  of them is loaded from its own variant, or from its source parsed without the module.  A variant is therefore
  consistent along its dependency chain: it can only see the declarations of its dependencies without the module;
- a `%requires` of one of them fails the compile: a module that requires the module cannot have a variant without it;
- the variant does not depend on the files of the modules that it is compiled without (its depfile does not name
  them, and qcc writes no candidate paths for them in `<depfile>.optional`): their installation must not rebuild it.

qcc's build manifest records the option (`without_modules`), only when it is given, so that a variant compile and an
ordinary one are never taken for each other.

## Loading a variant

`QoreModuleManager::loadBinaryModuleFromPath()` loads the module (`loadBinaryModuleFromPathIntern()`).  When that fails
because a module that the module requires cannot be loaded (`loadAOTBinaryModuleDependencies()` reports which, or the
module's initialization names it in its exception, `qore_binary_load_error_missing_module()`: a module that could not
be loaded, or whose initialization failed, which `%try-module` treats alike), and the variant for the set of missing
modules exists beside the module, the variant is loaded instead.  The variant is accepted only if its recorded
`unavailable_optional_modules` are **exactly** the missing modules; otherwise it is another module than the one that
the source is now (`AOT-MODULE-STALE`), and the error of the module stands: the source is loaded, as without a
variant.  When the variant also fails because one more module is missing, the variant for both is tried; so a module
that requests two optional modules has a variant for each non-empty set of them.  When no variant can be loaded, the
error of the module itself is raised.

A failed initialization leads to the variant only if the module is loaded without restrictions (neither its Program
inherits any nor does restricted code load it), and if the optional module was initialized without them, too.
Otherwise the initialization can have failed because of the restrictions, and the error of the module stands.  A failed
module stays registered for the process, so the second condition is about the load that initialized it, which can be an
earlier one: `QoreAbstractModule::setInitFailed()` records whether the module's Program had restrictions or restricted
code loaded it (`qore_load_has_restrictions()`), and `isInitFailureRestricted()` is also true for a module that code
that is not trusted chose (`isTenantChosen()`), as the limits of that code's sandbox can have ended the initialization.
Other code is refused such a module: this refusal is raised as it is, whether or not the initialization failed
(`aotRequiredDepFailure()`), and no variant is loaded, as the module that was requested can exist.  The record fails
closed: restrictions that the optional module sets itself count, and so does restricted code that loads a
library module, although the module has its own options then.

The first condition is checked where the module's initialization loads the optional module
(`qore_aot_module_init_v3()`).  Where the loader loads the optional module itself, before the initialization
(`loadAOTBinaryModuleDependencies()`), only the record is checked: when the optional module's initialization has
failed earlier without restrictions, restricted code that loads such a module gets its variant, as the failure does
not come from the restrictions.

Only an initialization that failed for good counts: an exception of the module's `init` closure.  When a constant or a
static variable of a compiled optional module cannot be initialized, or its initialization is interrupted, the module
is not marked as failed, as its initialization can be tried again; the error is raised with its own code (qore#9747),
and no variant is loaded.

A module that is refused for its own code (`AOT-MODULE-RESTRICTED`) is not loaded from a variant either.

An optional module that a restriction refuses before it is registered (its own code uses what the restriction forbids)
could not be loaded: the variant without it is loaded, with restrictions too.  The module's source does the same:
`%try-module` takes the branch without the refused module.  The refused module is not loaded in either case.

A variant of a build tree is checked like the module itself (`qore_build_aot_module_is_stale()`): it has a dependency
file of its own, and when one of the sources that it lists has changed since the variant was compiled, the variant is
not loaded, and the error of the module stands, followed by the variant's `AOT-MODULE-STALE`: the source is loaded, if
any, as without a variant (qore#9306).

Nothing in the AOT binary format changes: the existing `unavailable_optional_modules` field identifies a variant, and
the loader derives the candidate from the name of the missing module.

A variant that the module search found is judged where the module was found, by its own file name there (its
`QoreModuleFoundIn` has the variant's name), so its trust and its path are those of a file in the same directory.

The path of a variant names the module, not the variant: the feature of a module file ends at the first `-` or `.` of
the file name (`get_feature_from_path()`), so `Program::loadModule(get_module_hash().DataProvider.filename)` works for a
module that was loaded from its variant.

A variant is used only when the module cannot be loaded: when the optional module is available, the module's own
`.qmod` is loaded, and the variant is not read.  The exception is a load by the path of the variant itself: without a
source module, the variant is then loaded with the warning `BINARY-MODULE-STALE`, and the module stays without the
optional part for the whole process, also for code that requires it by its name later.

## Modules compiled against a module that is loaded from its variant

A module that requires a module with a variant (a module that requires `DataProvider` but does not request `xml`
itself) has no variant of its own, and is compiled against the module's `.qmod`.  It is loaded from its own `.qmod`
when its dependency is loaded from the dependency's variant:

- the check of a build tree that a module is loaded with the files of the modules that it was compiled against
  (`checkAOTModuleDependencyFiles()`) accepts the variant of a file that the module was compiled against;
- a module that uses a declaration that only the dependency's branch with the optional module has fails when it is
  initialized (a symbol is missing), and its source is loaded instead, as before.

## The build

`QORE_USER_MODULE_AOT_RULES()` (`cmake/QoreMacros.cmake`) compiles the variants of a module whose sources request one
of `QORE_QMOD_OPTIONAL_VARIANT_MODULES` (`xml;msgpack` by default) with `%try-module`: one per non-empty set of the
requested modules, linked into the source `qlib` directory beside the
module's link (`QORE_AOT_LINK_SOURCE_MODULES`), and installed beside the module's `.qmod`.  `QORE_QMOD_OPTIONAL_VARIANTS`
(on by default) turns them off.  The module's target `<name>-qmod` builds its variants too, as they are compiled from
the module's sources: rebuilding a module rebuilds them, and never leaves variants compiled from its old sources beside
it (qore#9306); `<name>-qmod-variants` builds them by name, and `<name>-qmod-main` builds the module alone.  A module
that requires another orders its own `.qmod` on the other's `<name>-qmod-main`, so that it does not wait for the
variants of the modules that it requires, which would put every variant on the build's critical path (the qmod phase
of a full build took 48% longer); its variants, which load the variants of the modules that they require, and its
`<name>-qmod` order on the other's `<name>-qmod`, which builds them (`QORE_QMOD_ADD_MODULE_DEPENDENCY()`; qore#9306,
qore#9005).  This order is safe: the compile of a module's `.qmod` loads a variant of a module that it requires only
when the build lacks one of the optional modules, and a variant that is not built yet or is older than its sources is
not loaded then; the module's source is loaded in its place (qore#9306).

The variants are installed by the qmod install component (`qore-qlib-aot`) with the module's `.qmod`, so the
`qore-qlib-aot` target, which `install-qore-qlib-aot` builds first, builds them too: it depends on every target
registered in the global property `QORE_QMOD_INSTALL_COMPONENT_TARGETS`, where `QORE_USER_MODULE_AOT_RULES()` puts
`<name>-qmod-main`, `<name>-qmod` and `<name>-qmod-variants` when it creates them (qore#8499; `examples/test/cmake/test_qlib_aot_component.py`).

The cost is one more qcc compile per variant (12 qlib modules have variants, one each) and the disk of the variants,
about the size of their modules.
