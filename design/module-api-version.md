# Binary module API version

## Rule

A binary module is compiled against the public Qore headers (`include/qore`, outside `include/qore/intern`) and
carries their inline code, their type layouts and the calls they make into exported functions.  Qore loads a binary
module only if the module API it declares (`QoreModuleInfo::api_major` / `api_minor`, set from
`QORE_MODULE_API_MAJOR` / `QORE_MODULE_API_MINOR`) is in `qore_mod_api_list` (lib/ModuleManager.cpp), which holds only
the current API, and the module file name (`<name>-api-<major>.<minor>.qmod`, derived from the header by CMake)
changes with it.  What a user sees for a module built for another API:

- looked up by its feature name (`%requires`, `load_module("name")`), the loader tries only
  `<name>-api-<supported>.qmod` and `<name>.qmod`, so the module is not found; the `LOAD-MODULE-ERROR` then names each
  `<name>-api-<major>.<minor>.qmod` file of the feature with an unsupported API in the module path (flat and split
  form; the API is read from the file name, the module is not loaded): "...; found '<path>' built for module API <old>:
  rebuild it for module API <current>" (`qore_append_unsupported_api_modules()` in lib/ModuleManager.cpp);
- loaded by its path, its description function is read and the module is refused with "API mismatch, module supports
  API <old>, however only version <current> is supported".

**Any change to the public headers that a module compiled with the previous headers would get wrong must increment
`QORE_MODULE_API_MINOR`** (or `QORE_MODULE_API_MAJOR` for an incompatible redesign of the module interface), in the
same commit, with a release note that modules must be rebuilt:

- inline code whose behavior changes (for example how a `QoreValue` is created, referenced or released);
- the layout of a type that a module creates, embeds or accesses inline (members, base classes, virtual functions);
- the meaning or the signature of an exported function or method that a module calls, or of a callback it implements.

Adding new exported functions, or new types that old modules do not use, needs no bump.

## History

- 2.0 (46560a8429, 2026-02-06, Qore 3.0 development): `QoreModuleInfo`-based registration.  2.0 never shipped in a
  release.
- 2.1 (Qore 3.0): covers all public ABI changes made during Qore 3.0 development after 2.0, none of which bumped the
  API.  They were found through the #5519 crash: f3f91cda6c (#5519) made `QoreValue::makeEnum()`, which was inline and
  created a non-owning enum value, exported and owning a reference to the enum declaration, released by `discard()`;
  a module built with the 2.0 headers created its enum constants without that reference, and the libqore that
  released them over-released the declaration (a stale installed `yaml-api-2.0.qmod` crashed at process exit in
  `QoreEnumMember::deref()`, AOTUnresolvedSymbolDiagnostics.qtest "binary-module types").  A review of the 342 commits
  to the public headers since 46560a8429 found, among others:
  - `InputStream`/`OutputStream::isIoThreadSafe()` inserted in the middle of the vtable;
  - the native iteration virtual methods appended to `QoreIteratorBase`;
  - new virtual methods in `AbstractPollableIoObjectBase`, `AbstractPollState` and `AbstractHttpPollConnection`;
  - `QoreValue`: the inline NULL bool (6da99f6f2e), the NaN-boxing tag ranges (83a5bbb500) and inline short strings
    (0304ffbec8);
  - 64-bit program IDs and the `pgm_id` layout (8004006ee2);
  - the `ExceptionSink` count semantics (9fb539f3da);
  - the `QoreStackLocation` ABI (86ee672a22).
  - `QoreModuleInfo::ns`, through which a module registers the namespace that module teardown purges, with
    `QoreNamespace::purge()` (module namespace teardown, merged with this bump).
- 2.2 (Qore 3.0, #5831): appends native callback dispatch entries to `ResolvedCallReferenceNode`; modules built
  for the previous API are refused. See the lexical callback entries below.
- 2.3 (Qore 3.0): `QoreModuleInfo::cmd_caller_aware` (after `ns`), `QoreModuleCommandRestrictions` and
  `QoreModuleCommandContext`, through which a module command handler judges the code that issues a command (#5699).
  The struct grew a field that a module writes in its description function, before the library can check its API, so
  a 2.3 module loaded by a 2.2 library (whose struct has no such field) would write past it; a 2.3 module that such a
  library may load sets the field only if `is_module_api_supported(2, 3)` is true.  2.2 libraries were already
  installed in development images when the field was added, so the API was incremented and 2.2 modules are refused.

  The native code produced by qcc for calls that hand temporaries to methods uses two additive libqore exports,
  `qore_rt_try_enter_native_method_v1` and `qore_rt_leave_native_method_v1` (#6860). The compiler reserves a
  256-byte, 16-byte-aligned buffer per calling frame. The module API stays at 2.3. AOT images using these entries
  require the matching AOT format and runtime identity.

`QoreExternalConstant::getDomain()` adds a nonvirtual accessor for reflection under API 2.3 (#7506).

- 2.4 (Qore 3.0): value holders transfer an opaque tag together with its owned registration (#6049).
  Modules compiled with the 2.3 inline `releaseAs()` would lose track of that registration when they
  extract a raw node from the new library. Rebuild them with the matching headers.

`QoreReflectionCaller::allowsClassDomain()` and a `QoreReflectionCallCheckHelper` constructor that takes the class
add a nonvirtual member function and a constructor for reflection under API 2.4 (#8073); the existing constructor and
the layout of both classes are unchanged.

`qore_class_check_deleted_owner()` adds an exported function for reflection under API 2.4 (#8073 review).

`QoreExternalVariant::getDeprecationMessage()` adds a nonvirtual member function for reflection under API 2.4 (#96);
the layout of the class is unchanged.

`QoreCallContext` and `QoreCallContextHelper` (new opaque classes in the new header `qore/QoreCallContext.h`, feature
macro `_QORE_HAS_CALL_CONTEXT`) are added under API 2.4 (#8158).

`qore_rt_dbg_step_aot()` adds an exported function under API 2.4 (#5567): the step event of a statement of native code
compiled with qcc -g that runs while a debugger is attached.  The native code declares it weakly, as the native method
entries above, so that an image reaches the AOT runtime identity check on a runtime without it; the declaration is a
runtime-identity source, so such images require the matching runtime identity.

`qore_rt_make_string_len_v2()`, `qore_rt_make_ascii_string_len_v2()`, `qore_rt_int_to_string_v2()` and
`qore_rt_to_string_v2()` add an exception sink for allocation failures under API 2.4 (#8958). Dynamically linked
AOT images reference them weakly so that an older runtime reaches the runtime identity check even with eager
binding. The declarations contribute to the runtime identity. Static links use strong references.

`qore_rt_pseudo_type_v2()`, `qore_rt_pseudo_toNumber_v2()` and `qore_rt_sprintf_int_fixed_v2()` take an exception
sink under API 2.4 (#8958), with the same linkage and runtime identity requirements as the string helpers above.

`qore_rt_list_push_int_in_place_unchecked_v2()`, `qore_rt_list_push_float_in_place_unchecked_v2()`,
`qore_rt_list_push_bool_in_place_unchecked_v2()`, `qore_rt_list_append_exact_v2()` and `qore_rt_hash_reserve_v2()`
take an exception sink for storage growth under API 2.4 (#8958). They use the same linkage and runtime identity
requirements as the string helpers above. No helper without a sink is kept beside them: the reader refuses the images
that called one (format 66 and older).

`qore_get_startup_environment()` and `qore_get_startup_environment_value()`, with their feature macro
`_QORE_HAS_STARTUP_ENVIRONMENT` (qore/SystemEnvironment.h), add exported functions under API 2.4 (#8215); no
existing declaration or layout changes.

`TypedHashDecl::createRuntime(label)`, `addRuntimeMember(name, type, xsink)`, `sealRuntime(xsink)`, `isRuntime()` and
`getRuntimeCount()` and `getProgramRuntimeCount(pgm)` (#8764), with their feature macro `_QORE_HAS_RUNTIME_HASHDECL` (qore/TypedHashDecl.h), add exported
methods under API 2.4 (#2152); the layout of `TypedHashDecl` does not change (the state is in its private part).
The identity of a runtime hashdecl is allocated by the library, not by the caller, and the seal is enforced in every
build: the header record (`cmake/module-api-headers.txt`) is updated for these additive methods, which nothing built
against an earlier 2.4 header can call or depend on.

`QoreClass::setVariantCallableCheck()`, its callback type `q_external_variant_callable_t` and the code flag
`QCF_CONDITIONAL_ACCESS` (feature macro `_QORE_HAS_QCF_CONDITIONAL_ACCESS`) are added under API 2.4 (#8285); the
class layout is unchanged, and a module built with the previous headers does not use them.  Since #8463 the callback
type has no exception specification (it was `noexcept` in the first #8285 headers, which did not compile before C++17
and mangled the setter differently); the change was recorded without an API increment because no released module
uses the interface, and a module built against those interim headers must be rebuilt.

`QoreExternalProgramContextHelper` records an entry into a Program that code restricted from external information
makes as a lent Program call (#8670) in the library, so that every binary module that enters another Program with it
makes the record, also one built before #8670 (a record made by the module would fail open with such a module); its
private data pointer names a class of the library's own (`QoreExternalProgramContextPriv`), with no
change of the class's layout or of a mangled name, so the API stays 2.4.

`AbstractDestructorPrivateData` (qore/AbstractPrivateData.h, feature macro `_QORE_HAS_DESTRUCTOR_PRIVATE_DATA`) adds an
exported class under API 2.4, which private data inherits beside `AbstractPrivateData`; the layout and the virtual
functions of `AbstractPrivateData` do not change, and a module built with the previous headers does not use it.

`DateTime::formatErrorInput()` adds an exported function under API 2.4 (#8427); no existing declaration or layout
changes, and a module built with the previous headers does not use it.

`qore_rt_object_param_mark()` adds an exported function under API 2.4 (#8337): the mark of the object of an object
parameter with a real reference on the fast entry of native code.  The native code declares it weakly (unless it is
linked statically with libqore), so that an image loaded eagerly (`LD_BIND_NOW`) by a runtime without it reaches the AOT
runtime identity check; where the symbol is absent the code marks the object with `qore_rt_object_slot_replace()` as
before.  The declaration is a runtime-identity source, so such images require the matching runtime identity.

`ParseOptionMap::map`/`rmap` (`qore/ParseOptionMap.h`), `QoreEncodingManager::emap`/`amap`/`mutex`
(`qore/QoreEncoding.h`), and `QoreBreakpoint::lck_breakpoint`/`breakpointList` (`qore/QoreProgram.h`) are changed from
`private` static data member objects to `private` `DLLLOCAL` static references to never-destroyed storage under API 2.4
(#8518); all are `private` static members (no class layout, vtable, inline code, or exported API used by modules
changes).  `QoreBreakpoint::lck_breakpoint` and `QoreBreakpoint::breakpointList` previously lacked `DLLLOCAL` and so
were emitted as exported data symbols despite being `private` and unreferenced by any inline header method or binary
module; dropping those private exports requires no API bump.

`QoreClassOwnerModuleHelper` (with the feature macro `_QORE_HAS_CLASS_OWNER_MODULE_HELPER`) adds an exported class under
API 2.4 (#7858): a binary module that creates classes on demand for any Program (the jni module) records itself as
their owner; its deleted `operator new` (it is stack-only) adds no symbol.

`qore_dbi_check_reconnect()` (with the feature macro `QORE_HAS_DBI_CHECK_RECONNECT`, qore/DBI.h) adds an exported
function under API 2.4 (#8669): a DBI driver checks a reconnect that it makes on its own with it; no existing
declaration or layout changes, and a driver built with the previous headers does not use it (it reconnects to the
checked addresses without checking them again).

`qore_dbi_msg_restricted()` and `qore_dbi_raise_connect_denied()` (with the feature macro
`QORE_HAS_DBI_CONNECT_DENIED_MSG`, qore/DBI.h) add two exported functions under API 2.4 (#10174): a DBI driver uses
them to emit neutral connection denial messages for sandboxed or restricted callers without naming values of the
connection; no existing declaration or layout changes, and a driver built with the previous headers does not use them.

`enumTlsVerifyMode` (qore/QoreEnumDecl.h), `QoreFtpClient::setSslVerifyMode()` and
`QoreFtpClient::getSslVerifyMode()` add exported symbols, and `QORE_SSL_VERIFY_MODE_UNSET` (qore/common.h) a macro,
under API 2.4 (#8721); the default of `HttpClientConnectionManagerBase::Options::ssl_verify_mode` changes from
`SSL_VERIFY_NONE` to `QORE_SSL_VERIFY_MODE_UNSET` (the connections follow the process-wide TLS verification mode), with
no layout change: a module built with the previous headers sets an explicit `SSL_VERIFY_NONE`, which turns
verification off as before.

`HttpClientConnectionManagerBase::Options::ssl_pinned_cert_der` (qore/HttpClientConnectionManager.h), the certificate
pinned for the servers, is appended to the struct under API 2.4 (#8723): it changes the size of the struct, which no
binary module creates or embeds (the in-tree modules do not use the manager), and the offsets of its other members are
unchanged.
Checked on 2026-12-06 before keeping 2.4: no binary module includes `qore/HttpClientConnectionManager.h` or uses
`HttpClientConnectionManagerBase` or its `Options` (by value, `sizeof`, aggregate initialization or a subclass) in the
embedding application checked or in any of the 42 `qoretechnologies` module repositories (GitHub code search and local clones): module-amqp, module-cairo, module-easyexif, module-fsevent, module-geos, module-git, module-grpc, module-imagemagick, module-jni, module-json, module-kalman, module-krb5, module-linenoise, module-magic, module-markdown, module-msgpack, module-mysql, module-nats, module-ncurses, module-odbc, module-openldap, module-oracle, module-pdf, module-pgsql, module-process, module-proj, module-python, module-sqlite3, module-ssh, module-ssh2, module-sybase, module-sysconf, module-tar, module-treesitter, module-uuid, module-v8, module-vss, module-xml, module-xmlsec, module-yaml, module-zip, module-zmq.

`qore_pin_path()`, the `qore_pinned_path_*()` functions, the opaque type `QorePinnedPath`, the flag
`QORE_PIN_RESOLVE_LEAF_LINK` and the inline holder `QorePinnedPathHolder` (feature macro `_QORE_HAS_PINNED_PATH`,
qore/QoreSandboxManager.h) are added under API 2.4 (#8548): exported functions and a type that a module built with the
previous headers does not use; the holder's inline code only calls the new functions, and no existing declaration or
layout changes.  The flags `QORE_PIN_TREE` and `QORE_PIN_ENTRY` are added later under API 2.4: a module tests
`#ifdef QORE_PIN_TREE` for both; a module built with them gets `EINVAL` from a library that does not know them, which
refuses the operation.
`QoreSandboxManager::checkFilesystemTreeAccess()`, added with them, is a new nonvirtual exported member function; the
layout of the class is unchanged.  A module that calls it does not load with a library that does not have it, or ends
with a symbol lookup error at the first call when symbols are bound lazily.

`QoreURL::hasPort()` adds a nonvirtual exported member function under API 2.4 (#8710): whether a URL gives a port,
also port 0, which `getPort()` returns as for no port; the layout of the class is unchanged, and a module built with the
previous headers does not use it.

`QoreFdStreambuf`, `QoreFdIStream`, and `QoreFdOStream` (`qore/QoreFdStreambuf.h`, feature macro
`_QORE_HAS_FD_STREAMBUF`) add exported descriptor-backed C++ stream classes under API 2.4 (#8639) with out-of-line
implementations in `libqore`; no existing declaration or layout changes.

`QoreQuiescentWaitHelper` (with the feature macro `_QORE_HAS_QUIESCENT_WAIT_HELPER`, qore/qore_thread.h) adds an
exported class under API 2.4 (#8758): a binary module makes its blocking waits quiescent points of the retirement of
types with it (see derived-type-retirement.md "Quiescent waits (1c)"); its deleted `operator new` (it is stack-only) adds
no symbol, and a module built with the previous headers does not use it (its waits hold back the free of retired
declarations, as before).  As with every additive 2.4 export, a module built with the macro loads into an earlier 2.4
library (modules are opened with lazy binding) and the dynamic linker ends the whole process with a symbol lookup
error at its first wait (with immediate binding, `RTLD_NOW` or `-z now`, the load fails instead).

`QoreClass::setReleasePrivateDataAfterDestructors()` (qore/QoreClass.h, with the feature macro
`_QORE_HAS_RELEASE_PRIVATE_DATA_AFTER_DESTRUCTORS` in qore/Qore.h) adds a nonvirtual exported member function under
API 2.4 (#8753): a builtin class marked with it (and without a destructor) keeps its private data until all the
destructors of an object have run; the flag is in the private part of the class, so the layout of `QoreClass` is unchanged, and a module built
with the previous headers does not use it.

`AbstractHttpPollConnectionPriv` (qore/AbstractHttpPollConnection.h) gets an exported destructor, the exported
`getLink()` and a private `std::atomic<AbstractHttpPollConnectionLink*>` member under API 2.4 (#9092): the HTTP client
poll operations hold a weak, checked link to their connection in place of a raw pointer.  The member changes the
layout of the class and of `HttpClientConnectionBase` (qore/HttpClientConnection.h), which derives from it; the change
is recorded without an API increment because both classes are new in Qore 3.0, no released module uses them, and no
binary module in the Qore module repositories creates or derives from them (only `libqore`'s own HTTP/1, HTTP/2 and
HTTP/3 connections do); a module built against the earlier 2.4 headers that derives from either class must be rebuilt.
`HttpClientConnectionBase` also gets the protected member `body_send_count` under API 2.4 (#9919), the number of threads
that send a request body on the connection, recorded without an API increment for the same reason.

`QoreExternalProgramHold` (with the feature macro `_QORE_HAS_EXTERNAL_PROGRAM_HOLD`, qore/QoreProgram.h) adds an
exported class under API 2.4 (#8856), whose constructor and destructor are exported and whose data is private (a
pointer): it holds a Program against its deletion without entering it, so that the reflection module can read the
values of a Program that another thread deletes.  No existing declaration or layout changes, and a module built with
the previous headers does not use it.

`qore_location_receiver_view_combine()` (with the feature macro `_QORE_HAS_LOCATION_RECEIVER_VIEW_COMBINE`,
qore/qore_thread.h) adds an exported function under API 2.4: logger_bin makes the location view of the copy of an
appender with it.  No existing declaration or layout changes, and a module built with the
previous headers does not use it.

`qore_cancellable_openat()` and `qore_enable_open_cancellation()` (with the feature macro `_QORE_HAS_CANCELLABLE_OPEN`,
qore/qore_thread.h) add two exported functions under API 2.4: an open of a named pipe that a cancellation ends, and
the signal for it in an application that disables the library's signal handling.  No existing declaration or layout
changes, and a module built with the previous headers does not use them.

`QoreCallerCodeMark` (with the feature macro `QORE_HAVE_CALLER_CODE_MARK`, qore/QoreSandboxManager.h) and
`qore_get_location_for_caller_and_receiver()` (with the feature macro `_QORE_HAS_CALLER_AND_RECEIVER_LOCATION_VIEW`,
qore/qore_thread.h) add an exported class and an exported function under API 2.4 (#9613): library code marks the code
that it runs for the host (an appender's formatting) and decides the host's external information and the locations
of call sites for the code entered since the mark only.  The class has an exported constructor and exported
predicates and private data that a module holds by value (logger_bin keeps it in a helper on the stack), so a change
of its members is a change of a type layout that requires a new module API version.  No existing declaration or
layout changes, and a module built with the previous headers does not use them.  The mark's parameter of
`qore_get_location_for_caller_and_receiver()` (`const QoreCallerCodeMark* mark = nullptr`) was added after the
function was first exported for #9613, which changed its mangled name; no release shipped the earlier signature.
`QoreCallerCodeMark::stackMayReadExternalInfo()`, an exported static predicate, decides for the whole stack as for a
mark made at its bottom: the message of a logging event, which is kept for every reader, renders with it.

The three overloads of `qore_program_find_decl_namespace()` (for a `QoreClass`, a `TypedHashDecl` and a `QoreEnumDecl`,
qore/QoreReflection.h) and `TypedHashDecl::getProgramDepRef()` (with the feature macro
`_QORE_HAS_TYPED_HASH_DECL_PROGRAM_DEP_REF`, qore/TypedHashDecl.h) add exported functions and a nonvirtual exported
member function under API 2.4 (#8591): the reflection module finds the namespace of a declaration in the Program that
it is in, and retains the Program that declares a typed hash, as either can be deleted in another thread.  The layout
of `TypedHashDecl` is unchanged, and a module built with the previous headers does not use them.

`QoreDeclarationValuesForCheck` (qore/QoreSandboxManager.h, with the feature macro
`QORE_HAVE_DECLARATION_VALUES_FOR_CHECK`) adds an exported class under API 2.4 (#6948): the values visitors of the
reflection module's classes add the values that a declaration holds (constants, static and global variables, default
values) to the list that the registration checks walk; it is new, its layout is private (one pointer), and a module
built with the previous headers does not use it.  `qore_register_sandbox_held_class_descriptor()` (with
`QORE_HAVE_SANDBOX_HELD_CLASS_DESCRIPTOR`) is added with it, for a descriptor function that holds the Program of the
class that it returns on a `QoreDeclarationValuesForCheck`; `qore_register_sandbox_class_descriptor()` and its callback
type `q_sandbox_described_class_t` keep the signature that modules built with the earlier 2.4 headers call (changing
it would have needed an API increment: an installed reflection module failed to load with an undefined symbol), and
the registration checks refuse the objects of a class registered with it, as such a function cannot hold the Program.

`qore_call_reference_set_values_visitor()` (qore/CallReferenceNode.h, with the feature macro
`QORE_HAVE_CALL_REFERENCE_VALUE_CHECK`) adds an exported function and a function type under API 2.4: a module names the
values that the call references of one of its classes hold, for the registration checks.  The function is registered
by the exact type of the class and not declared as a virtual function of `ResolvedCallReferenceNode`, as that would
change the virtual table that modules built with the previous headers derive from.

`qore_ascii_tolower()`, `qore_ascii_toupper()`, `qore_ascii_strcasecmp()`, `qore_ascii_strncasecmp()` and
`qore_ascii_casecmp_sized()` (qore/common.h) add inline functions under API 2.4 (#9175), and the inline comparators
`ltcstrcase`, `ltstrcase` and `eqstrcase` there compare with them (`qore_ascii_strcasecmp()`, and
`qore_ascii_casecmp_sized()` for `ltstrcase`) instead of the C library's `strcasecmp()`: protocol tokens are compared
without regard to ASCII case whatever the locale of the process.  No exported symbol or layout changes; in the C
locale both comparisons order strings without NUL bytes alike, so a module built with the previous headers (which
keeps its own inline copy of the old comparators) agrees with the library except under a locale that folds ASCII
letters otherwise.

`QoreClass::setConstructorRunsBaseClassConstructors()`, `QoreClass::constructorRunsBaseClassConstructors()` (qore/QoreClass.h)
and `QoreObject::execBaseClassConstructors()` (qore/QoreObject.h), with the feature macro
`_QORE_HAS_BUILTIN_BASE_CLASS_CONSTRUCTOR_ARGS` (qore/Qore.h), add nonvirtual exported member functions under API 2.4
(#8874): a builtin constructor runs the constructors of the base classes of its class itself, with arguments it
chooses; the flag is kept in the private part of the class, so no layout changes, and a module built with the previous
headers does not set it (the base classes are constructed before its builtin constructors, as before).  As with every
additive 2.4 export, a module built with the macro loads into an earlier 2.4 library (modules are opened with lazy
binding) and fails with a symbol lookup error at its first call of the new functions (in its initialization).

`QoreString::needsEncodingConversion()` (qore/QoreString.h, with the feature macro
`_QORE_HAS_STRING_NEEDS_ENCODING_CONVERSION`) adds a nonvirtual exported member function under API 2.4 (#8722): it
tells whether `QoreString::convertEncoding()` converts the text to an encoding, which it does for another encoding and
for a string in a generic Unicode encoding (`"UTF-16"`, `"UTF-32"`) that starts with a byte order mark (#8709).  The
inline `TempEncodingHelper` compares the encodings first, as before, and calls it for a string that is already in the
encoding asked for when that is not UTF-8, which is never a generic encoding.  Whether an encoding is generic is
private to the library (`qore_encoding_private::isGenericUnicode()`), so the inline code cannot decide it;
`convertEncoding()`, the value helpers, `string()` and `convert_encoding()` use the same private rule
(`qore_string_private::needsEncodingConversion()`).  The change of inline behavior is recorded without an API
increment: a module built with the previous headers keeps the old behavior (it uses such a string as it is, as every
released version did) and nothing it does goes wrong in another way, and no layout changes.  A module built with the
new headers must run with a library that exports the function: keep the runtime paired with the headers.  As with
every additive 2.4 export, such a module loads into an earlier 2.4 library (modules are opened with lazy binding) and
fails with an unresolved symbol (symbol lookup error) at its first use of `TempEncodingHelper` with a string that is
already in the encoding asked for, if that is not UTF-8: ordinary strings too, ex: an ISO-8859-1 string for
ISO-8859-1.

The `TempEncodingHelper` constructors, `set()` and its private `set_intern()` are declared
`__attribute__((always_inline))` with GCC-compatible compilers (#8722), so that their code, which calls
`QoreString::needsEncodingConversion()` out of line, is inlined into every caller and the common paths pay no call (in
the library, GCC had stopped inlining `set_intern()` into many callers once the check was added). The attributes change
no declaration, behavior or layout: a compiler without them compiles the same code, without the forced inlining, and a
module built with the previous headers has its own copy of the same code. The header record
(`cmake/module-api-headers.txt`) is updated without an API increment.

`QoreEnumMember` (qore/QoreEnumDecl.h) gains a private `uint64_t identity` and the public inline `getIdentity()` under
API 2.4 (#8633), and its layout grows by 8 bytes.  Modules use enum members through pointers to members that the library
created (`QoreEnumDecl::findMember()`, `QoreEnumDecl::findMemberByValue()`, `QoreEnumMemberIterator::getMember()` and
the member pointer of an enum `QoreValue`), and `===` of enum values is compared in the library, so a module built with
the previous headers is not affected.  There is no feature macro.  A module built with the new headers that calls
`getIdentity()` must be paired with a library that has this field: earlier 2.4 libraries, which do not, are incompatible
with such a module, as the inline call reads past the end of the member (undefined behavior): nothing reports the
mismatch at load or at the call.  The header record (`cmake/module-api-headers.txt`) is updated without an API
increment.

`QoreClass::setVariantCallableObjectCheck()`, its callback type `q_external_variant_callable_object_t` and the feature
macro `_QORE_HAS_VARIANT_CALLABLE_OBJECT_CHECK` (qore/QoreLib.h) are added under API 2.4 (#8566): a check of the
variants with `QCF_CONDITIONAL_ACCESS` that also gets the object of the call, called instead of the check of
`setVariantCallableCheck()` (#8285) while it is set.  The class layout is unchanged (the check is held in the private
part of the class), `setVariantCallableCheck()` is unchanged, and a module built with the previous headers does not use
the new check.  As with every additive 2.4 export, a module built with the macro loads into an earlier 2.4 library
(modules are opened with lazy binding) and fails with a symbol lookup error at its first call of the setter.

`qore_rt_take_param_raw()` and `qore_rt_take_param_raw_aot()` add exported functions under API 2.4 (#8304): a standard
entry of native code that calls its fast entry moves the value of a parameter of no reference type out of its runtime
variable with them, keeping a reference that the variable holds (see `design/standard-entry-wrapper.md`).  AOT code
declares `qore_rt_take_param_raw_aot()` weakly in the same way (unless it is linked statically with libqore); where the
symbol is absent the code does the same with the exports that it had before: it loads a reference that the variable
holds with `qore_rt_load_local_raw_aot()` and moves any other value with `qore_rt_take_param_aot()`, so the behavior
does not depend on the presence of the export.

`qore_object_is_sandbox_governed()` (with the feature macro `_QORE_HAS_SANDBOX_GOVERNED_OBJECT_QUERY`,
qore/QoreSandboxManager.h) adds an exported function under API 2.4 (#9328): whether an object itself was created while
a sandbox governed the code that created it, the C++ counterpart of `SandboxManager::isGovernedObject()`.  It reads
what the object records in its private data (`qore/intern`, which is not installed), so no public declaration or
layout changes, and a module built with the previous headers does not use it.  As with every additive 2.4 export, a
module built with the macro loads into an earlier 2.4 library (modules are opened with lazy binding) and fails with a
symbol lookup error at its first call.

`QoreHttpClientObject::getDefaultPathString()` and `QoreHttpClientObject::getConnectionPathString()`
(`qore/QoreHttpClientObject.h`) add two nonvirtual exported member functions under API 2.4 (#9664): thread-safe
owned-copy counterparts to `getDefaultPath()` and `getConnectionPath()` taken under the client's lock.  The layout of
`QoreHttpClientObject` and all existing methods are unchanged, and a module built with the previous headers does not
use them.  The header record (`cmake/module-api-headers.txt`) is updated without an API increment.

`QURL_MODE_COMPAT`, `QURL_MODE_WARN`, `QURL_MODE_STRICT` and `QURL_MODE_MASK` (qore/QoreURL.h) add macros under API 2.4
(#8827): the URL parse mode as a field of two bits (bits 4 and 5) of the options of `QoreURL`; no existing declaration,
inline code or layout changes, and a module built with the previous headers does not use them.  Unlike a missing
export, nothing fails when the headers and the library differ: an earlier 2.4 library ignores the bits, so a module
built with the macros that asks for `QURL_MODE_STRICT` (or `QURL_MODE_WARN`) silently gets the compatibility reading
there, which accepts URLs that the strict reading refuses or reads with another host.  A module that depends on the
strict reading for a security decision must therefore be paired with a library that has the modes (Qore 3.0 as
released).

The macro `QORE_OPT_HTTPCLIENT_PERSISTENT_CONNECTION` (qore/QoreLib.h), the name of the option that marks the binding
of a persistent `HTTPClient` to its connection, is added under API 2.4 (#9677). No class layout, signature or inline
function of the public headers changes, and a module that uses the name reads the option at run time, so the API is
not incremented.

Seven nonvirtual exported member-function overloads (`send()` with `bool pre_encoded`, `sendWithRecvCallback()` with
`bool pre_encoded`, `sendWithOutputStream()` with `bool pre_encoded`, and `startPollSendRecv()` with `bool pre_encoded`)
are added to `QoreHttpClientObject` (`qore/QoreHttpClientObject.h`) under API 2.4 (#10013). The layout of
`QoreHttpClientObject` and all existing signatures are unchanged, and a module built with the previous headers does not
call the new overloads. The header record (`cmake/module-api-headers.txt`) is updated without an API increment.

Three nonvirtual exported member functions are added under API 2.4: `QoreFtpClient::setMaxResponseBodySize()` and
`getMaxResponseBodySize()` (`qore/QoreFtpClient.h`, #10296), and `QoreSandboxManager::getMemoryRefusals()`
(`qore/QoreSandboxManager.h`). No class layout, existing signature or inline code changes, and a module built with the
previous headers does not call them. The header record is updated without an API increment.

`BinaryNode::preallocate(size, xsink)` (`qore/BinaryNode.h`) adds a nonvirtual exported member function under API 2.4: it
raises an exception if the memory cannot be allocated.  The inline functions `readHelper()`, `readNonBlockHelper()` and
`readWithTimeoutHelper()` of `InputStream` (`qore/InputStream.h`) call it, and hold the number that a read returns
against its limit with the new inline function `checkCount()`.  No layout or existing signature changes, and both forms
of `preallocate()` are `[[nodiscard]]`.  A module built with the previous headers works as before, and gets the new
checks of the inline functions when it is built again.  The feature macros are
`_QORE_HAS_BINARY_PREALLOCATE_EXCEPTION` and `_QORE_HAS_INPUT_STREAM_CHECK_COUNT`.  As with every additive 2.4 export, a
module that is built with the new headers and reads from a stream with these functions loads into an earlier 2.4 library
(modules are opened with lazy binding), and the process ends with a symbol lookup error at the first such read: such a
module must be paired with a library that has the export.  The header record (`cmake/module-api-headers.txt`) is updated
without an API increment.

`qore_raise_access_refusal()`, `qore_raise_access_refusal_errno()`, `qore_count_access_refusal()`, `QoreAccessProbe`,
`QoreAccessDeciderHelper`, the enumeration `QoreAccessKind` and the nonvirtual member function `QoreSandboxManager::getAccessRefusals()`
(`qore/QoreSandboxManager.h`, #10461) are added under API 2.4; the feature macro is `_QORE_HAS_ACCESS_REFUSALS`.  No class
layout, existing signature or inline code changes.  A module that raises the exception of a refused access itself works
as before, and its refusals are not counted; one that calls the new functions must be paired with a library that has
them.  The header record (`cmake/module-api-headers.txt`) is updated without an API increment.

`QoreReflectionCaller` (`qore/QoreReflection.h`, #7938) checks reading and writing separately under API 2.4.  The existing
names (`Access::Value`, `appliesMemberAccess()`, `checkClassElementAccess()`, `canUseObjectElementClass()`,
`appliesModuleExports()`, `canSeeNamespace()`, `canSeeDeclaration()`, `canSeeClass()` and `canSeeVariant()`) answer for
reading and navigation only; `Access::Write` and the added functions with `Write` in their names answer for writes, calls
and the creation of objects.  The meaning of exported functions changes with that; the change is recorded without an API
increment because no released module uses the interface: only the reflection module does, which is built and installed
with the library.  A reflection module built with earlier 2.4 headers must be rebuilt together with the library.  The
added private member is in the padding at the end of the class, whose size (56 bytes on 64-bit platforms) is unchanged.
`QoreSandboxCapture` has a new friend class, which changes no layout.

`QoreFormatBounds` (`qore/QoreLib.h`) has the added member `expand_shared` at its end under API 2.4, which makes the
struct larger.  The header record is updated without an API increment, because no release has the struct and no binary
module of the qoretechnologies repositories uses it or the functions that take it (`q_format_bounded()`,
`q_get_format_bounds()` and the bounded `sprintf()` functions).  A module that uses them and was built with earlier 2.4
headers must be rebuilt together with the library.

`QoreFile::hasAcl()` adds an exported nonvirtual member function under API 2.4 (#10326).

The functions of `AbstractSmartLock` and `RWLock` that take the internal mutex (`get_tid()`, `cond_count()`, the lock
owner queries and the destructor of `AbstractSmartLock`) are exported instead of inline under API 2.4 (#9941).  The
layout and the virtual functions are unchanged.  A module built with the earlier headers keeps its own copies of the
previous code and works as before; it uses a lock that a thread of the parent held at a `fork()` in the child only
after it is rebuilt.

`qore_cancellable_openat()` and `qore_enable_open_cancellation()`, with the feature macro `_QORE_HAS_CANCELLABLE_OPEN`,
add exported functions under API 2.4.

`q_sb_check_alloc()` and `q_sb_has_memory_limit()` (qore/QoreSandboxManager.h) add exported functions under API 2.4
(#10368, #10369): a check of a request for memory against the limit of the sandbox, and whether there is one.  The
inline read methods of `InputStream` call the first; a module built with the earlier headers keeps its own copies of
them without the check, and works as before.  They call it through the inline `q_sb_check_large_alloc()`, which allows
a size of up to `Q_SB_UNCHECKED_BYTES` (64 KiB) without a check, as trusted code can still have a few bytes to read in
a call that is over its limit.

`qore/QoreSandboxManager.h` declares the class `QoreSandboxManager` before its first use, so that the header compiles
alone.  This changes nothing for a module.

## Guard

`tools/qore-module-api-headers.py` hashes the installed public header set: the files that
`install(DIRECTORY include/qore ...)` in CMakeLists.txt installs, read with its `PATTERN ... EXCLUDE` list (so `intern/`
and the excluded files are not hashed, and the headers without an extension, such as `qlist`, `safe_dslist`,
`vector_map` and `vector_set`, are), with comments removed and whitespace kept only between two word characters.  In a
git checkout it hashes the files of `include/qore` that git tracks (`git ls-files`), so that untracked files in a
development tree (`.DS_Store`, `*.orig`, `*.rej`, editor swap files) do not fail it; in a source tarball, every file of
the directory.  The
hash is recorded with the module API it was recorded for in `cmake/module-api-headers.txt`.  Resolve and stage all index conflicts under `include/qore` before checking or updating the record.  The check fails when:

- the hash differs and the API does not: the author either increments `QORE_MODULE_API_MINOR` (a change that a
  compiled module would get wrong), or, for a change that cannot affect a compiled module (a new function or type
  that old modules do not use), records the headers with `tools/qore-module-api-headers.py --update` and gives the
  reason in the commit message;
- the API differs from the recorded one: the API was incremented, and `--update` records the headers for it.

It runs as `examples/test/cmake/test_module_api_headers.py` (the CMake tests of CI, of the RPM `%check` and of the
Debian build, and locally with `python3 -m unittest discover -s examples/test/cmake`).  It catches a forgotten bump such
as that of #5519 at review time; it cannot decide by itself whether a change is ABI-relevant, which is the reviewer's
decision.  An abidiff baseline of libqore and of the headers could decide part of it (a follow-up).

## Stale module files in build trees

When the API changes, CMake writes `<name>-api-<new>.qmod` but does not remove `<name>-api-<old>.qmod`, which then stays
in an incrementally built tree, where tools that look for a module file by a pattern find it.
`qore_remove_stale_module_api_files(<target>)` (cmake/QoreMacros.cmake) adds a post-build step that runs
`cmake/QoreRemoveStaleModuleApiFiles.cmake` to remove the other `<name>-api-<major>.<minor>.qmod` files of the module
from its output directory (the module's file base name is `$<TARGET_FILE_BASE_NAME>`, which follows
`LIBRARY_OUTPUT_NAME` and `OUTPUT_NAME`; CMake 3.14, which lacks it, uses `OUTPUT_NAME` or the target name); the
`QORE_BINARY_MODULE*` macros call it (and so external modules built with the installed
macros), as do the in-tree modules that set their suffix themselves (dbi_test, the module-cpp-api test modules,
staticpgm, staticpgmcode and avrocppapi).
Test: examples/test/cmake/test_stale_module_api_files.py.

## Packaging

- RPM: `%global module_api` in qore.spec-multi gives libqore `Provides: qore-module(abi) = <api>`, and
  `%qore_module_api` in rpm/macros.qore names the module files of module RPMs; rpm/qore-requires.py makes each module
  RPM require the API of the qore that built it (`qore --latest-module-api`).
- Debian: libqore20 `Provides: qore-module-abi-<major>.<minor>`, from the header through debian/module-api.py in
  `override_dh_gencontrol`, so that a module package can depend on the module API it was built for.
- examples/test/cmake/test_module_api_version.py checks that these name the API of the header.

Test: examples/test/module-cpp-api/module-api/module-api-version.qtest, in every execution mode: apiold (declares API
the preceding minor, built as `apiold-api-<previous>.qmod`) is not found by its feature name and the error names its file, and is refused by
its path with the API mismatch; apicur (the current headers) loads and reports the current API; the hint names each file of a
feature with an unsupported API in the flat and the split form and no other file.

## Lexical callback entries (#5831)

`ResolvedCallReferenceNode::invoke()` now calls the appended `dispatchValue()` slot. The base implementation
scopes canonical native compatibility semantics and calls the module's existing `execValue()` override; an
explicit source-bound invocation uses the appended `dispatchLexicalValue()` slot. Native subclass source does
not need to change. Internal Qore references and closures place their existing execution bodies in the new
ordinary slot, preserving one virtual dispatch and using their declaration-bound argument filters.

The public vtable changes, so `QORE_MODULE_API_MINOR` is incremented in the same change. The assigned version is 2.2. `qore_mod_api_list` continues to contain only the current API, and older
modules are refused by the existing API-mismatch path. Rebuild every external module against the new headers.
No AOT serialization layout, opcode, or feature bit is added; the runtime identity changes.

The same unpublished API 2.2 change adds an internal `AbstractCallReferenceNode::getSandboxBoundCallback()`
slot. Its default returns no edge; the runtime sandbox wrapper exposes its borrowed, immutable callback through
an override. Cycle scanning therefore identifies wrappers without RTTI name comparisons on ordinary callbacks.
Existing native subclasses inherit the default unchanged. This slot also applies safely to unresolved call
references; no data member or node type is added.
