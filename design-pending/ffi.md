# Calling C Libraries from Qore: the `ffi` Module

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Accepted on 2026-12-26 as a module in the Qore repository (`modules/ffi`); not implemented. A small trial
was run. Section 10 has the decisions.

**Target:** phase 1 in Qore 3.1 (qore#10168).

**Reviews:** two independent reviews each of drafts 1 and 2; draft 3 has the last changes that they asked for.

**Relation to `binary-structures-and-ffi.md`:** that design describes binary records in the language (`bindecl`,
estimated at 15 to 20 weeks) and says that calling C needs a design of its own. This is that design. Its first version
**does not wait for `bindecl`**.

## 1. Summary

To use a C library, somebody must write a binary module in C++ today, and build it for each platform. For many libraries
only a few calls are needed. With the module `ffi`, this is a few lines of Qore, and nothing is compiled:

```qore
%requires ffi

Ffi::Library z("libz.so.1", "
    unsigned long crc32(unsigned long crc, const unsigned char *buf, unsigned int len);
    const char *zlibVersion(void);
");
int crc = z.crc32(0, data, data.size());
```

The declarations are copied from the header or manual of the library. Python (`ctypes`, `cffi`), PHP, Ruby and LuaJIT
have the same.

**The price:** a wrong declaration or argument can crash the process or damage its memory, and Qore cannot prevent this.
So the module is a tool for trusted code only (section 7).

## 2. Trial

A module of 60 lines called functions of three system libraries through `libffi`, with checks of number and type of
arguments (installed Qore 3.0.0, Linux x86-64):

|!Call|!Time with the loop
|`labs(int)` through `ffi`|463 ns
|`pow(double, double)` through `ffi`|452 ns
|a method of the same module that adds two numbers|503 ns
|the builtin function `abs(int)`|434 ns
|an empty loop|77 ns

So a call with numbers costs about as much as any builtin call, and no support in the compiler is needed for this. Calls
with structures and strings were not measured.

`libffi` also gave the same layout as the C compiler for a structure with a nested one, and C code (`qsort()`) could
call back into C code through it. A callback into Qore code was not tried.

## 3. Declarations

The module reads a part of C: function prototypes, `typedef`, `struct`, `union`, `enum` with constant values, and the
standard types such as `size_t` and `uint32_t`. It does not read `#include`, macros, inline functions or bit fields; an
error names the line and what is not supported.

*Why C text and not Qore types?* C types have no equal in Qore: `long` has 4 or 8 bytes, `char` can be signed or not. A
text that is copied from the manual has fewer errors than one that is translated by hand. The module takes the sizes
from the platform where it runs, so `long` and `size_t` are right on x86-64 and ARM.

*Structures* need care. A manual often shows only some of the members: `struct tm` has two more in glibc than in POSIX,
and a block made from the short form is too small, so that C code writes behind it. The size and offsets can therefore
be stated in the declaration (`struct tm size 56`), which is checked, and the documentation says to copy structures from
the header of the platform.

All functions are looked up when the library is opened, so a missing one is an error at the start, not later. The author
can give several names for a library (`("libz.so.1", "libz.1.dylib")`); the first that is found is used.

## 4. Values

|!C|!Qore, as argument|!Qore, as result
|integer types|`int`; a value that does not fit raises `FFI-RANGE-ERROR`|`int`; an `unsigned long` above the largest `int` is a `number`
|`float`, `double`|`float`, `int`|`float`
|`bool`|`bool`|`bool`
|`const char *`|`string`, converted to the encoding of the library object (default UTF-8); one with a zero byte is refused. `Ffi::Memory` if C keeps the pointer. `NOTHING` for `NULL`|`string`, a copy up to the zero byte; `NOTHING` for `NULL`
|`const void *`, `const unsigned char *`|`binary`, `Ffi::Memory`, `Ffi::Pointer`, `NOTHING` for `NULL`|`Ffi::Pointer`
|`char *`, `void *` (not `const`)|`Ffi::Memory`, `Ffi::Pointer`, `NOTHING` for `NULL`; never a `string` or `binary`|`Ffi::Pointer`
|pointer to a type without a known content (`sqlite3 *`)|`Ffi::Pointer` of this type; another type is refused|`Ffi::Pointer` of this type
|`T **`, `int *` for a result|`Ffi::Out`, see below; `NOTHING` for `NULL` if the function allows it|`Ffi::Pointer`
|`struct`|hash with the names of the members|hash
|pointer to `struct`|`Ffi::Memory` made with `lib.make("struct tm")`, `Ffi::Pointer`|`Ffi::Pointer`
|function pointer|`code` (section 6)|`Ffi::Pointer`

A `string` or `binary` is never given to a parameter without `const`: Qore values can be shared, and the function would
change them for everybody.

A result `const char *` is copied up to the zero byte and not released. If the caller must release it, or if it has no
zero byte at the end, `lib.raw("name")` says that this function gives a pointer. The declaration stays as in the header.

**Results through parameters** are very common in C:

```qore
Ffi::Out db = lib.out("sqlite3 *");
int rc = lib.sqlite3_open("test.db", db);
# SQLite can give an object to release also when the call failed, or none
*Ffi::Pointer p = db.get() ? lib.owned(db.get(), "sqlite3_close_v2") : NOTHING;
if (rc) {
    throw "DB-ERROR", p ? lib.sqlite3_errmsg(p) : "out of memory";
}
```

A result can point into an argument, such as the rest of a text that a function did not read. If the argument was a
`string`, its converted copy is gone after the call, and so is the pointer. The code must use a `Memory` in this case.

There are no automatic conversions of strings to numbers. The number of arguments must be right.

## 5. Memory

- **`Ffi::Memory`** is a block with a known size that Qore owns. Reading and writing is checked against the size:
  `mem.get("tm_year")`, `mem.set("tm_year", 126)`, `mem.toBinary()`, `mem.toHash()`.
- **`Ffi::Pointer`** is an address that came from C. Its size is not known. It can be given to other functions and
  compared with `NULL`. To read from it, the code must say how much: `ptr.read(100)`, `ptr.readString(max)`. This is not
  checked.
- **Release:** if C code gives an object that must be released, the declaration of the release function is given once:
  `lib.owned(ptr, "close")`. The function is called when the last reference in Qore ends, or earlier with `p.release()`.
  `p.disown()` gives the object back to C. All `Pointer` objects that come from the same one in Qore share this state,
  so none of them can be used after the release, also not in another thread. If C gives the same address a second time,
  Qore does not know that. A release waits for calls that use the pointer; in a callback of such a call it would wait
  for itself, so there it is made when the call returns.
- **The release function** must always succeed: `sqlite3_close()` can refuse, so `sqlite3_close_v2()` is right. The
  library stays loaded until all of its owned pointers are released.
- **Lifetime:** Qore keeps the library and all arguments until the call returns. If C keeps a pointer longer, the code
  must use a `Memory` and keep it.

## 6. Calls

- **Errors in C style:** `errno` is saved after each call and given by `lib.errno()` for the thread.
- **Other threads run** during a call, as Qore has no global lock. If the library is not safe for threads, the option
  `serialize` allows one call at a time.
- **A call cannot be cancelled** and has no time limit. For code with a cancellation request, the module refuses to
  start a new call, but it does not end one.
- **Callbacks:** a `code` value can be given for a function pointer, for calls in the same thread before the function
  returns. If it raises an exception, C code cannot handle it: the callback returns an error value, further callbacks of
  this call return it without running, and the exception is raised when the call returns. There is no value that is
  right for all: 0 means "go on" for some functions, and is an invalid pointer for others. So the author gives it with
  `lib.callback(code, <error value>)`, and a callback with a result cannot be made without it.
- **Callbacks that C keeps**, or calls from threads of its own, need a rule for their end and for errors after the call.
  They are not supported at first; the documentation says that such functions must not be used.
- **`serialize`:** a callback that calls the same library again raises an exception instead of waiting for itself.
- **Variable arguments** (`printf()`): not in the first version.

## 7. Restricted code

C code does what it wants, whatever the sandbox says.

- **Every** method of every class has the domain `UNCONTROLLED_API`, also the one through which the functions of a
  library are called by name, and opening a library also has `FILESYSTEM`. So code without these rights cannot call
  anything, also not with an object that trusted code gives it, or through reflection. If it should, the trusted code
  wraps the object in a class of its own with the domains that are right.
- Such code can load the module, as it can load others, but loading does nothing.
- Destructors run without a check of domains. So the release function of an owned pointer must be one of the library's
  declared functions, fixed by trusted code when the pointer is made.
- The process can turn the module off for all code; this is checked before a library is opened.
- Opening a library runs its start code. A name without a path is searched by the system as for any program; a relative
  path is refused.

## 8. What it is not for

- Libraries in C++, as names and objects differ by compiler.
- Libraries whose interface is made of macros, or changes its structures between versions.
- Interfaces with many calls and callbacks: a binary module is safer, and is checked by a compiler.

The documentation should say this at the start, and that a library with a Qore module should be used through that.

**`bindecl` later:** when it exists, a `bindecl` value can be given for a pointer to a structure. Nothing in this design
must change for that.

## 9. Phases and tests

|!Phase|!Content|!Done when
|1|declarations, numbers, strings, binaries, `Memory`, `Pointer` with types, `Out`, owned pointers, structures by pointer, `errno`|SQLite can be opened, asked and closed from Qore, on x86-64 and ARM, Linux and macOS
|2|callbacks in the calling thread, structures by value|`qsort()` and a library with callbacks work
|3|callbacks that C keeps or calls from other threads, variable arguments, `bindecl`|own design

The module is part of the Qore repository, in `modules/ffi`, and has the version of Qore, like the other binary modules
there. Its only need is `libffi` (MIT licence). As for `mongodb`, the module is built when the library is found and
left out otherwise, so that Qore itself does not depend on it. The CI images and the packages of Qore need `libffi` with
its headers. As the module then comes with most installations of Qore, the rules of section 7 must be complete in phase 1.

**Tests:** a small C library that is built with the tests and returns what it got: every type with its limits; layout of
structures compared with the compiler; wrong numbers and types of arguments; strings with zero bytes and other
encodings; callbacks that raise; pointers that are released twice, given to the wrong function, or released while a call
runs; threads; restricted code with an object given to it; declarations made at random (see `property-testing.md`);
valgrind and AddressSanitizer.

## 10. Decisions

|!#|!Question|!Decision
|1|Do this without waiting for `bindecl`?|yes
|2|Declarations as C text?|yes
|3|Refuse `string` and `binary` for parameters without `const`?|yes; it prevents the worst mistakes
|4|Where?|in the Qore repository, `modules/ffi`; the proposal was an external module
|5|When?|phase 1 in 3.1, the other phases later; no change in libqore is needed

## 11. Not checked

- ARM, macOS, Alpine and Windows; systems that forbid making code at run time (SELinux, macOS), which callbacks may
  need.
- Reading C declarations: whether to write a small parser or use an existing one.
- Whether the public C++ interface has all that is needed for callbacks and the check for restricted code.
- The time of calls with structures and strings.
