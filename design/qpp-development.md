# QPP Development Guide

This document describes how to develop Qore classes using the QPP (Qore Pre-Processor) system, including class creation, common patterns, and useful techniques.

## Overview

QPP files (`.qpp`) are processed by the `qpp` tool to generate C++ code that implements Qore classes. The generated code handles argument parsing, type checking, and integration with the Qore runtime.

## File Structure

### 1. Create the QPP File

Create `lib/QC_ClassName.qpp` with the following structure:

```cpp
/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_ClassName.qpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.
    [license text...]
*/

#include <qore/Qore.h>
// Additional includes as needed

// Private data class (optional)
class ClassNamePriv : public AbstractPrivateData {
public:
    // Implementation details
};

//! Brief description of the class
/** Detailed description of the class.

    @par Example:
    @code{.py}
ClassName obj();
obj.method();
    @endcode

    @since %Qore X.Y
*/
qclass ClassName [dom=DOMAIN; arg=ClassNamePriv* priv; ns=Qore];

/** Constructor documentation
*/
ClassName::constructor() {
    // Implementation
}

/** Method documentation
*/
returntype ClassName::methodName(type param) {
    // Implementation
}
```

### 2. Create the Header File

Create `include/qore/intern/QC_ClassName.h`:

```cpp
/* -*- mode: c++; indent-tabs-mode: nil -*- */
#ifndef _QORE_CLASS_CLASSNAME_H
#define _QORE_CLASS_CLASSNAME_H

#include <qore/Qore.h>

DLLLOCAL QoreClass* initClassNameClass(QoreNamespace& ns);

#endif
```

### 3. Register in CMakeLists.txt

Add the QPP file to the build:

```cmake
set(QPP_SOURCES
    # ... existing files ...
    lib/QC_ClassName.qpp
)
```

### 4. Register in QoreNamespace.cpp

Add the include and initialization:

```cpp
// In includes section (around line 45-100):
#include "qore/intern/QC_ClassName.h"

// In StaticSystemNamespace::StaticSystemNamespace() (around line 1100-1300):
qns.addSystemClass(initClassNameClass(qns));
```

## Important Guidelines

### Reserved Words

**Do not use Qore reserved words as method names.** Common reserved words include:
- `remove` - use `del` instead
- `delete` - use `del` instead
- `new` - use `create` instead
- `throw` - use `raise` instead
- `switch`, `case`, `default`
- `if`, `else`, `while`, `for`, `foreach`
- `return`, `break`, `continue`
- `class`, `namespace`, `public`, `private`

### Object Parameter Handling

When methods accept Qore objects (like `Socket`), the QPP processor generates a `HARD_QORE_VALUE_OBJ_DATA` macro call that creates a `ReferenceHolder<Type>` automatically. The reference is decremented when the `ReferenceHolder` goes out of scope. No manual wrapping is needed.

```cpp
nothing ClassName::methodWithSocket(Socket[QoreSocketObject] socket, int events) {
    // socket is a ReferenceHolder<QoreSocketObject> - cleanup is automatic

    // Use operator-> for method calls (returns T*):
    if (!socket->isOpen()) {
        xsink->raiseException("ERROR", "Socket not open");
        return QoreValue();
    }

    // Use operator* to get the raw T* pointer when needed:
    some_function(*socket);

    // Use .release() to transfer ownership (prevents auto-deref):
    other_object->takeSocket(socket.release());
}
```

Key points for working with object parameters (which are `ReferenceHolder<Type>`):
- `socket->method()` works via `operator->()` which returns `T*`
- `*socket` returns `T*` via `operator*()` — use where a raw pointer is needed
- `**socket` dereferences the raw pointer — use where a `T&` reference is needed
- `socket.release()` transfers ownership by returning `T*` and releasing the holder
- `if (socket)` works via `operator bool()`
- For optional parameters (`*Type[Class] param`), the holder may be null

### Return Values with Exceptions

Builtin code may raise an exception and still return a value: `strtoint()` returns the clamped value of an
out-of-range number together with `STRTOINT-ERROR`, and many builtins simply `return rv;` after raising.  This is
allowed, and nothing needs to be released before returning, but a value returned with an exception is never used:

- **Contract:** no caller receives a value together with an exception raised by the call it made.  Callers in every
  execution engine (the AST and IR interpreters, JIT and AOT code, and C++ API callers such as
  `QoreProgram::callFunction()`) may therefore treat a call that raised an exception as one that returned no value.
- **Enforcement:** every builtin function and method variant calls its implementation through
  `qore_eval_builtin_call()` (`include/qore/intern/BuiltinFunction.h`): when the call raised an exception, the value
  is released there and `QoreValue()` is returned.  An exception that was already raised before the call is not the
  call's, so the value is returned unchanged in that case.
- **When adding a builtin variant type**, call the implementation through `qore_eval_builtin_call()` as well;
  `examples/test/module-cpp-api/builtin-exception-result/` checks the contract for functions, normal methods and
  static methods in every execution mode and from AOT code.
- Constructors, destructors and copy methods return no value and are not affected.

The public signature types (`q_func_t`, `q_external_func_t`, `q_method_t`, `q_external_method_t`,
`q_external_static_method_t` in `include/qore/common.h`) document the same contract for module authors.

### Accessing the QoreObject* for Object Parameters

When you have an object parameter like `Socket[QoreSocketObject] socket`, the QPP macro `HARD_QORE_VALUE_OBJ_DATA` (defined in `include/qore/params.h`) creates two variables:

1. `socket` - a `ReferenceHolder<QoreSocketObject>` managing the referenced private data
2. `obj_socket` - the `const QoreObject*` wrapper (prefixed with `obj_`)

This is useful when you need the `QoreObject*` rather than just the private data:

```cpp
nothing EventLoop::del(Socket[QoreSocketObject] socket) {
    // socket is automatically a ReferenceHolder<QoreSocketObject>
    // Use obj_socket (the QoreObject*) for operations that need the object pointer
    // For example, looking up by object identity in a map
    el->removeByObject(const_cast<QoreObject*>(obj_socket), xsink);
}
```

The naming pattern is `obj_<parameter_name>`:
- `Socket[QoreSocketObject] socket` -> `obj_socket` is the `const QoreObject*`
- `ReadOnlyFile[File] file` -> `obj_file` is the `const QoreObject*`
- `Mutex[AbstractSmartLock] mutex` -> `obj_mutex` is the `const QoreObject*`

**Use case example**: When maintaining a map of registered objects (e.g., an event loop), you may need to look up by `QoreObject*` to handle cases where the underlying resource (socket fd, file handle) has been closed but the object is still registered.

### Setting Member Values in QPP Constructors

Both `self->setValue("member", val, xsink)` and `self->setMemberValue("member", cls, val, xsink)`
have consuming ownership semantics (as of %Qore 3.0) — the reference in `val` is transferred
to the object.  For regular (non-`private:internal`) members, `setValue` is preferred because
it is slightly cheaper and does not require a class argument; from inside a constructor,
`runtime_get_class()` is the class being constructed, so `setValue` can reach every member of
the class, including `private` members.  Use `setMemberValue(cls, ...)` only when an explicit
class context is required — typically from external C++ code that needs to set
`private:internal` members on behalf of a specific class.

### Documentation Format

Use Doxygen-style comments:
- Class description: `//!` brief line followed by `/** detailed */`
- Method documentation: `/** ... */` before the method
- Use `@par Example:` for code examples
- Use `@param`, `@return`, `@throw` for parameter/return/exception docs
- Use `@since %Qore X.Y` for version information
- A function or method with functional domains (`dom=...`) or code flags (`flags=...`) needs a long comment (the
  `/** ... */` block after the `//!` line): qpp inserts the `@par Restrictions:` and `@par Code Flags:` paragraphs
  into it, and fails if it is missing (see [Diagnostics and Exit Status](#diagnostics-and-exit-status))
- Every member declaration of a `hashdecl` needs a `//!` comment (optionally followed by a `/** ... */` long
  comment); a member line without one is an error, since it would be left out of the hashdecl.  Blank lines and
  `//` and `/* ... */` comments between the members are allowed
- A function or constant group starts with a `///@{` line after its `/** @defgroup ... */` comment (blank lines
  may come between them), or with `@{` in the comment; anything else after the comment, such as a `namespace`
  declaration, which belongs after `///@{`, is an error, since it would be read as part of the group description

### Domain Flags

Common domain flags for the `qclass` declaration:
- `NETWORK` - Network operations (sockets)
- `FILESYSTEM` - File system operations
- `THREAD_CONTROL` - Thread management
- `PROCESS` - Process control
- `DEFAULT` - No restrictions

### Namespace

The `ns=` attribute in the `qclass` declaration controls the namespace path used for documentation
and the value returned by `Class::getPathName()` in the reflection API.

For classes directly in the `Qore` namespace:
```cpp
qclass ClassName [dom=NETWORK; arg=ClassNamePriv* priv; ns=Qore];
```

For classes in a sub-namespace of `Qore`, use the **full path** including `Qore::`:
```cpp
qclass ClassName [arg=ClassNamePriv* priv; ns=Qore::ML; flags=final];
```

**Important:** The `ns=` value must match the full namespace path as registered in the module's
`ns_init` function. If the `QoreNamespace` is created with `"Qore::ML"` and added to `qns`, then
`ns=` must be `Qore::ML` (not just `ML`). A mismatch causes `getPathName()` to return an
incomplete path, which breaks tools like `qjar` (JNI bytecode generation) that rely on absolute
namespace paths for class resolution.

Examples from existing modules:
- Core classes: `ns=Qore` (e.g., `Socket`, `File`)
- Thread classes: `ns=Qore::Thread` (e.g., `Mutex`, `Queue`)
- SQL classes: `ns=Qore::SQL` (e.g., `Datasource`, `SQLStatement`)
- Reflection classes: `ns=Qore::Reflection` (e.g., `Class`, `Method`)
- ML classes: `ns=Qore::ML` (e.g., `IsolationForest`, `DBSCAN`)

### Class Constants

A class constant is declared in the class's qpp file after its `qclass` line, with a leading documentation comment,
as `const Class::NAME = value;` (qore#1789).  The value has the syntax of the value of a namespace constant (an
integer, a float, a string, a relative date such as `5s` or `250ms`, `bool(...)`, `qore(...)`, a hash, ...), and the
definition can continue on the following lines up to its `;`:

```cpp
//! The default time that a graceful shutdown waits for the in-flight requests of the sessions to complete
/** It is the default of the \c drain_timeout argument of @ref constructor()
*/
const Http3ServerPollOperation::DefaultDrainTimeout = 5s;
```

qpp registers the constant on the class in its init function (`QC_<CLASS>->addBuiltinConstant()`, a public constant),
documents it in the class, writes it in the class's stub and lists it in the class's metadata (`"constants"`), so that
the builtin API identity follows it.  Errors:
- a constant of a class that is not declared in the file, or without a doc comment (a `const Class::NAME = ...` line
  without one would otherwise be copied into the C++ code);
- a constant defined twice, a name that is not an identifier, a missing value;
- a `qore_runtime()` or `qore_domain()` value, which only namespace constants support.

A C++ definition such as `const int Type::member = 1;` (with a type) is not a class constant and is copied as before.
Class constants that are still added by hand-written `addBuiltinConstant()` calls can be moved to this syntax.

### Enum Declarations

QPP supports Qore enum declarations. Add a documentation comment and a line starting with `enum`:

```cpp
//! HTTP/2 mode enum
/** @since %Qore 3.0 */
enum HTTP2Mode : int {
    //! HTTP/2 disabled
    Disabled = 0,
    //! HTTP/2 auto (default)
    Auto = 1,
    //! HTTP/2 required
    Required = 2,
};
```

Notes:
- Base types: `int` (default), `string`, `float`, or `number`.
- String enums require explicit values for all members.
- Enums are placed in the Qore namespace unless you include a namespace prefix in the name (for example,
  `Qore::HTTP2Mode`).
- Use `enum<HTTP2Mode>` or `*enum<HTTP2Mode>` in QPP type signatures.
- QPP emits an `init_enum_<EnumName>()` function; for system enums, call it from
  `lib/QoreNamespace.cpp` (it registers itself via `addSystemEnum()` internally).
- When used in QPP method signatures, enum parameters are passed to C++ as the enum's base type
  (`int64`, `const QoreStringNode*`, `double`, or `const QoreNumberNode*`).

#### Using Enums in Hashdecl Fields

When a hashdecl field references an enum type using `enum<EnumName>` or `*enum<EnumName>`, the
generated C++ code calls `enumPointer->getTypeInfo()`. This requires:

1. **Global enum pointer**: Declare and define a global `QoreEnumDecl*` pointer:
   ```cpp
   // In header file (e.g., yaml-module.h):
   DLLLOCAL extern QoreEnumDecl* enumMyEnumType;

   // In source file (e.g., yaml-module.cpp):
   QoreEnumDecl* enumMyEnumType = nullptr;
   ```

2. **Initialization order**: Initialize enums **before** hashdecls that reference them:
   ```cpp
   // In module init function:
   enumMyEnumType = init_enum_MyEnumType(ns);      // Initialize enum first
   hashdeclMyHashDecl = init_hashdecl_MyHashDecl(ns);  // Then hashdecl
   ```

3. **Hashdecl field syntax**: Use typed enum references in hashdecl fields:
   ```cpp
   hashdecl MyEvent {
       //! Required enum field
       enum<MyEnumType> type;

       //! Optional enum field
       *enum<MyEnumType> style;
   }
   ```

Example from the YAML module:
```cpp
// Enum definitions
enum Qore::YAML::YamlSaxEventType : int {
    StreamStart = 1,
    Scalar = 6,
    // ...
};

enum Qore::YAML::YamlScalarStyle : string {
    Plain = "plain",
    Literal = "literal",
    // ...
};

// Hashdecl using enum types
hashdecl YamlSaxEvent {
    enum<YamlSaxEventType> type;      // Required int enum
    *enum<YamlScalarStyle> style;     // Optional string enum
}
```

### Typed Code Types

QPP supports typed code types (`code<ReturnType(ParamTypes...)>`) for function/closure parameters and return
types. This enables type-safe callbacks and higher-order functions.

#### Basic Usage

```cpp
//! Applies a transformation function to each element
list<auto> ClassName::map(list<auto> input, code<auto(auto)> transformer) {
    // transformer is guaranteed to accept one argument and return a value
    QoreListNode* result = new QoreListNode(autoTypeInfo);
    // ...
}

//! Returns a typed closure
code<int(int)> ClassName::getMultiplier(int factor) {
    // Return type ensures the closure signature matches
}
```

#### Complex Type Parameters

Typed code types fully support complex nested types:

```cpp
// Code with complex parameter types
nothing ClassName::processData(code<int(hash<string, int>)> processor) {
    // processor takes a hash<string, int> and returns int
}

// Code with complex return types
code<hash<string, list<int>>()> ClassName::getDataFactory() {
    // Returns a closure that produces hash<string, list<int>>
}

// Deeply nested types
nothing ClassName::transform(code<list<hash<string, int>>(list<string>, int)> transformer) {
    // transformer: (list<string>, int) -> list<hash<string, int>>
}
```

#### Or-Nothing Code Types

Use `*code<...>` for optional typed code parameters:

```cpp
nothing ClassName::setCallback(*code<nothing(string)> callback) {
    // callback can be NOTHING or a closure matching the signature
}
```

#### Notes

- The return type in `code<ReturnType(...)>` can be any valid Qore type including `nothing`
- Parameter types support all complex types: `hash<K,V>`, `list<T>`, `softlist<T>`, etc.
- Varargs are supported: `code<int(string, ...)>` for closures accepting variable arguments
- Type checking happens at parse time; incompatible closures will cause parse errors

## Conditional Compilation (`#ifdef`) in QPP Files

The QPP processor **strips `#ifdef`/`#endif` blocks that wrap entire function or class declarations**.
This means you cannot conditionally compile away entire QPP functions or classes.

### What does NOT work

```cpp
// WRONG: qpp strips the #ifdef, so the function is always generated
#ifdef HAVE_FEATURE
string ClassName::optionalMethod() {
    return do_something();
}
#endif
```

### Correct pattern: always define the API, use `#ifdef` inside the body

To maintain a consistent API surface regardless of compile-time features, always define the
function/class and use `#ifdef` inside the body to throw `MISSING-FEATURE-ERROR` when the
feature is unavailable:

```cpp
string ClassName::optionalMethod() {
#ifdef HAVE_FEATURE
    return do_something();
#else
    xsink->raiseException("MISSING-FEATURE-ERROR",
        "this method requires feature X; check Capabilities before calling");
    return QoreValue();
#endif
}
```

This pattern is used throughout the codebase:
- `ql_crypto.qpp`: OpenSSL feature checks with `missing_openssl_feature()`
- `QC_OnnxModel.qpp`: ONNX Runtime availability check

### Stub classes for conditional features

When a class depends on a conditional library, provide a stub private data class in the header
so the class is always registered. Use `#ifdef` inside constructors to throw
`MISSING-FEATURE-ERROR`:

```cpp
// In QC_FeatureClass.h
#ifdef HAVE_FEATURE
class QoreFeatureClass : public AbstractPrivateData {
    // full implementation
};
#else
class QoreFeatureClass : public AbstractPrivateData {
    // stub - methods return nullptr / empty values
};
#endif
```

## Class Creation Checklist

1. [ ] Create `lib/QC_ClassName.qpp`
2. [ ] Create `include/qore/intern/QC_ClassName.h` with `initClassNameClass` declaration
3. [ ] Add to `CMakeLists.txt` QPP sources
4. [ ] Add `#include "qore/intern/QC_ClassName.h"` to `QoreNamespace.cpp`
5. [ ] Add `qns.addSystemClass(initClassNameClass(qns));` to `QoreNamespace.cpp`
6. [ ] Verify no reserved words used as method names
7. [ ] Verify object parameters are used correctly (`*param` for raw pointers, `.release()` for ownership transfer)
8. [ ] Build and test

## Diagnostics and Exit Status

qpp reports problems on stderr as `qpp: ERROR: ...` or `qpp: WARNING: ...`.  The rule (`lib/qpp.cpp`, `error()`,
`warning()` and `main()`):

- **An error** means that an output would be wrong or incomplete.  Every call to `error()` is counted.  qpp keeps
  going after an error wherever it can, so that one run reports every problem: all outputs (C++, documentation,
  Java, metadata, unit test, stub) are generated even after one of them has failed, and each continues with the
  next declaration of the file after one has failed.  Parsing a file stops at an error that it cannot recover from
  (the position in the file is unknown), and no outputs are written for that file; later input files are not
  processed then, because the definitions collected from a file (function groups, `qppval` and `qppinit` values)
  are global.
- When any error was reported, qpp exits with status 1 after a summary line (`N errors found ...; please correct the
  errors above and try again`), and removes every output file it wrote in that run (only regular files, never a
  device such as `/dev/stdout`).  A build tool that compares file times would otherwise take the output of the
  failed run, which is newer than its input, for an up-to-date result.  Write errors (for example a full disk) are
  errors too: `OutputFile::close()` checks them.
- **A warning** means that the output is still complete and correct, for example an input file name without the
  `.qpp` extension, a `@par Platform Availability` paragraph at the very end of a long comment (the generated
  paragraphs are then inserted at the start of the long comment), and documentation table issues without
  `--table-strict` (see `design/doc-tables.md`; with `--table-strict` they are errors).

Never report an error and then carry on as if the run had succeeded: use `error()` for anything that leaves an
output wrong or incomplete, `warning()` for anything else, and do not print diagnostics with `fprintf(stderr, ...)`
or `log()`.  `examples/test/bin/qpp/qpp-diagnostics.qtest` checks the rule; it runs qpp with the arguments that
`qore_wrap_qpp_value()` in `cmake/QoreMacros.cmake` passes.

## Common Errors

### "expression has no effect as a statement"
Usually means a reserved word was used as a method name. Rename the method.

### "reference to undefined type"
The class is not registered in `QoreNamespace.cpp`. Add the include and `addSystemClass` call.

### Type mismatch with object parameters
Object parameters are `ReferenceHolder<Type>`, not raw `Type*`. Use `*param` to get the raw pointer, `**param` to get a reference, or `param.release()` to transfer ownership.

## Example: Complete EventLoop Class

See `lib/QC_EventLoop.qpp` for a complete example including:
- Private data class
- Constructor/destructor
- Methods with object parameters
- Proper documentation
