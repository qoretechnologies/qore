# Calls of Builtin Pseudo-Methods Without Arguments

A call of a builtin pseudo-method without arguments on a value whose type is not known when the code is parsed
(`auto s = "abc"; s.size()`) resolves its variant at run time.  The ordinary call does that with
`CodeEvaluationHelper` (CEH), which also takes the thread's one-shot handoffs, checks the stack, sets the call's
runtime flags and return type, and pushes the builtin's frame.  Most of its work does nothing for such a call: there
are no arguments to evaluate or check, no defaults, no type parameters, no receiver object, and the pseudo-classes
have no Program to enter.  qore#7936 makes these calls with the part of the work that has an effect only.

## Which calls

`NormalMethodFunction::initPseudoNoArgsCall()` marks a method of a builtin pseudo-class once, when the classes are set
up (`pseudo_classes_init()`, after their ancestries are final).  It selects the first variant of the method's own list
that has no parameters: only such a variant matches a call without arguments perfectly (`match_call_arguments()`), and
the run-time variant search (`QoreFunction::runtimeFindVariantImpl()`) takes the first perfect match of the first
function of the inheritance list, so it is the variant that the search selects, and the variants of the ancestors are
never reached.  The method is marked only if that variant is a builtin normal method variant that none of the
filters of the search or of the call applies to:

|!Condition|!Why the ordinary path is kept otherwise
|no `QCF_NOOP`, `QCF_RUNTIME_NOOP`|the search skips such a variant depending on the runtime parse options
|no `QCF_NO_PARTIAL_ARGS`, `QCF_CONDITIONAL_ACCESS`|the search excludes such a variant in some calls
|no `QCF_USES_EXTRA_ARGS`|kept with the ordinary path for its extra arguments
|no `QCF_DEPRECATED`|no effect at run time (the warning is a parse warning), kept with the others
|no functional domain (`getFunctionality() == 0`, which includes the class's domain)|the search's domain check and `check_sandbox_uncontrolled_api()`
|no type parameters|their instantiation is set up by CEH
|public and not abstract|the access check of the search

`dbg_pseudo_no_args_eligibility()` checks the rule on builtin classes made for the check.  No variant of a builtin
pseudo-method has a domain or a deprecation flag today.

### Why the marks cannot become wrong

The pseudo-classes are built once in `pseudo_classes_init()` and are in no namespace; their methods are added only by
the generated `initPseudo*Class()` code.  The public `qore_pseudo_get_class()` returns a `const QoreClass*`, and no code
in the library or the modules adds a method to a pseudo-class after initialization.  The variants' flags and
functionality of a builtin variant are set by its constructor (`setFlag()` is called only for user variants loaded
from an AOT image).  So the method, its variants and their flags do not change after the marks are made.

### Which calls take the path

`NormalMethodFunction::evalPseudoMethodImpl()` (both the call by name and the call with a variant resolved when the
code was parsed or compiled) takes it for a marked method when:

- the call has no arguments (no list or an empty one);
- no variant was given, or the marked one was (a parse-time or compile-time resolution selects the same variant);
- no exception is pending in the sink: the ordinary call returns without running the builtin;
- no Program entry is pending on the thread (`qore_has_pending_program_entry()`): only an object method lookup
  leaves one, which the ordinary call releases.

## What the call does

`NormalMethodFunction::evalPseudoMethodNoArgs()` (`lib/QorePseudoNoArgsCalls.cpp`, compiled outside the single
compilation unit as `QoreAOTStringRuntime.cpp` is) makes the call in a `QoreBuiltinCallFrame`
(`include/qore/intern/QoreBuiltinCallFrame.h`), the frame that the AOT calls of `<string>::split()` and `trim()`
already used, then runs the variant's body with `BuiltinNormalMethodVariantBase::evalPseudoMethodIntern()`, the body
of the ordinary call (`CodeContextHelper`, the receiver's enum value or short string, `qore_eval_builtin_call()`).

The effects of the ordinary call (`CodeEvaluationHelper`, `lib/Function.cpp`), and what the call keeps:

|!Effect|!Where (ordinary call)|!Kept|!Reason
|take the call site (`take_runtime_call_location()`), the frame's location|`Function.cpp` CEH constructor|yes|the frame's and the exception's location; a call site not taken would apply to the next frame
|take the mark of a call reference's call (`rc_take_call_reference_call()`)|CEH constructor|yes|a mark not taken would apply the reference creator's options to a later call
|record a call that library code makes for a call reference that other code created as a foreign call reference frame (`qore_enter_foreign_call_reference_frame()`, qore#9135, qore#9172)|`initImpl()`|yes|the caller checks (`qore_builtin_caller_is_library_code()`, `qore_caller_of_builtin_caller_is_library_code()`) must not count the call as library code
|evaluate the arguments, release a pending Program entry for them|`qore_eval_call_args()`|no|no arguments; a pending entry takes the ordinary path
|exception pending before the call: no call|`evalPseudoMethodImpl()`|yes|takes the ordinary path
|`QoreSandboxProvenanceHelper`, receiver provenance and isolation check, builtin origin frame|`initImpl()`|no|only with a receiver object (`self`), which a pseudo-method call has not
|receiver type information|`initImpl()`|no|no receiver type information and no `self`
|stack check (`check_stack()`)|`initImpl()`|yes|the stack limit, a sandbox's limit, and an isolation-refused or lost sandbox, which closes the stack for every call
|take the caller's code (`QoreCallerCode {pgm, dom}`) of a callback's caller (`runtime_take_call_caller_parse_options()`)|`initImpl()`|yes|a caller not taken would apply to a later call; its options and decided domains are used only for a domain check and declared-domain relief, which the call has not (`getFunctionality() == 0`)
|enter the call's Program, module override, parse options swap|`initImpl()`|no|a pseudo-class has no Program (`qore_get_method_pgm_context()` gives nullptr)
|release a pending Program entry|`initImpl()`|no|a pending entry takes the ordinary path
|variant search, domain check, access check, `RUNTIME-OVERLOAD-ERROR`|`findVariantImpl()`, `runtimeFindVariantImpl()`|no|the marked variant is the one selected; it has no domain and is public
|type parameter instantiation, committed-variant check, defaults, excess arguments, `check_sandbox_uncontrolled_api()`|`prepareCallArgumentsImpl()`|no|no type parameters, no parameters, no arguments, no domain
|consume `qore_dbg_runtime_chosen_variant` (debug)|`initImpl()`|yes|consumed, so that it does not apply to another call
|check a `QCF_NO_DOMAIN_THROW` claim (debug)|`~CodeEvaluationHelper()`|yes|`~QoreBuiltinCallFrame()`
|the call type (builtin) and the frame's name (`<class>::<method>`)|`initImpl()`, `CodeEvaluationCallName`|yes|the frame in call stacks and exceptions; the name is made when the method is marked
|the return type for user `return` statements|`initImpl()`|yes|as the AOT frame does
|the runtime flags: the variant's flags, with the native semantic policy of a lexical call|`initImpl()`|yes|builtins read the native semantic policy (`<value>::toBool()` with `%strict-bool-eval`)
|push the builtin's frame, the builtin's runtime location while it runs|`initImpl()`|yes|exceptions and call stacks
|restore all of it|`~CodeEvaluationHelper()`|yes|`~QoreBuiltinCallFrame()`

There is no debugger or profiler hook, no cancellation point and no deprecation warning on the ordinary path of these
calls: the debugger's function hooks are called by user statement blocks only, and deprecation warnings are parse
warnings.

## Tests

`examples/test/qore/misc/pseudo-method-no-arg-calls.qtest` checks the values, the frame and location of an exception,
calls through a call reference, and the native semantic policy; with a debug library, it counts the calls that take
the path (`dbg_pseudo_no_args_calls()`), checks the marking rule and that a call with a variant given takes the path
with the marked variant only (`dbg_pseudo_no_args_eligibility()`), and compares each call with the ordinary one with
the thread's handoffs pending, with the call marked as a foreign call reference call inside an outer foreign frame
(which the call must restore), with the stack closed (with stack guard support, also with the call marked, where the
refused call records no frame), with an exception pending and with a Program entry of a dynamic method lookup
pending (`dbg_pseudo_no_args_handoffs()`).  Each kept effect and each condition of the path fails the
test when removed, except the return type, which none of these builtins reads (they run no user code).
