#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check that libqore exports no debug hook except the ones that are exported deliberately (qore#8546).

The debug builds of libqore define test hooks (functions and variables named qore_dbg_*, qore_rt_dbg_* and dbg_*)
that the debug functions of lib/ql_debug.cpp, the JIT and the tests use, and other debug-only code (the camelCase
methods QoreJIT::dbg*, the methods named ...ForTest, the builtin function f_dbg_node_info, the classes with a "Dbg"
word in their names; qore#8563).  An instance of a std template that names such a class, or a lambda of such a
function, as a template argument is a debug hook too (std::vector<QoreDbgX>::resize,
std::condition_variable::wait<C::dbgF()::{lambda()#1}>); it is reported as "<qualified name><hook>".  A hook that only
libqore uses is hidden (DLLLOCAL at its definition and at every declaration of it, and a wait with a predicate written
as a loop, as a lambda makes the instance of wait() that libqore exports); one that code outside libqore calls (the native code that
the JIT and qcc generate, or a test program) is exported deliberately with extern "C" DLLEXPORT, and is listed in the
allowlist (examples/test/runner/libqore-exported-debug-hooks.txt by default).  This script reads the dynamic export
list of the built library (ELF: "nm -D --defined-only", Mach-O: "nm -gU"), demangles it with c++filt, and fails for
each exported symbol that is a debug hook (see is_hook()) and whose qualified name (without parameters) is not in the
allowlist.

The reported names do not depend on the C++ standard library: the inline namespace of its ABI (libc++'s std::__1,
libstdc++'s std::__cxx11) and the ABI tags ("[abi:ne190102]", "[abi:cxx11]") are dropped, so a template instance is
reported as "std::vector::push_back<QoreDbgX>" with libstdc++ and with libc++, and one allowlist serves both.  Which
instances a library exports does depend on it: libc++ hides most of its inline functions (_LIBCPP_HIDE_FROM_ABI:
std::condition_variable::wait<Pred> is never exported), and clang gives a lambda the visibility of the function that
it is in, so a lambda of a hidden function is exported only in a GCC build.  A hidden (DLLLOCAL) class does not hide
every instance for it either: GCC gives an instance of a member template of a class in a namespace of default
visibility (std) the visibility of its class, whatever the visibility of its template arguments, and the libstdc++ of
GCC 13 (not that of GCC 15) copies and destroys the elements of a std::vector of a trivial type with such member
templates (std::_Destroy_aux<true>::__destroy(), std::__copy_move<...>::__copy_m()), so a debug-only class is kept out
of the std containers and algorithms (an initializer list instead of a std::vector, qore#9367).

A line of the allowlist is the qualified name of one symbol, or of one template instance as it is reported
("std::vector::resize<QoreDbgX>"); "#" starts a comment.  An entry that the library does not
export is not an error: a release build defines no debug hook.  examples/test/runner/test_libqore_exports.py runs it
against the build of the runner checks.

Usage: check-libqore-exports.py <build-dir or library> [--allowlist <file>]
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULT_ALLOWLIST = os.path.join(ROOT, "examples", "test", "runner", "libqore-exported-debug-hooks.txt")

#: the unqualified names of debug hooks: functions and variables (qore_dbg_x, qore_rt_dbg_x, qore_intern_dbg_x, dbg_x, the
#: builtin functions f_dbg_x, the camelCase methods dbgX, and the methods that only the debug functions use: ...ForTest)
HOOK_NAME = re.compile(r"^(?:(?:qore_dbg_|qore_rt_dbg_|qore_intern_dbg_|dbg_|f_dbg_|dbg[A-Z])|\w*[a-z]ForTest$)")

#: the names of classes and structs of debug hooks: any name with a "Dbg" word (QoreDbgX, DbgX, QoreAOTDbgX,
#: QoreSocketDbgX, QoreSandboxDbgX, QoreCallDispatcherDbgUse), which a member of exports.  The word is the debug-only
#: spelling, and it matches the debug-only types of the debugger too (DbgAttachFrameTable): those are hooks.  The
#: classes of the debugger that spell the word out (QoreDebugProgram, ...) are not debug hooks
HOOK_CLASS = re.compile(r"^[A-Za-z0-9]*?Dbg[A-Z]")

#: a qualified identifier of a demangled name (a lambda of a function is "Class::dbgFunction(int)::{lambda()#1}": the
#: identifiers are Class and dbgFunction)
IDENTIFIER = re.compile(r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*")

#: namespaces of the libraries that libqore links in: their names are not ours
FOREIGN_NAMESPACES = ("llvm", "std", "__gnu_cxx")

#: the inline namespace of the ABI of a C++ standard library after "std::" (libc++: __1, or __ndk1 on Android;
#: libstdc++: __cxx11), which the reported names drop
STD_INLINE_NAMESPACE = re.compile(r"^std::__(?:\d+|ndk\d+|cxx11)::")

#: an ABI tag of a demangled name ("[abi:ne190102]" of libc++, "[abi:cxx11]" of libstdc++), which the reported names
#: drop
ABI_TAG = re.compile(r"\[abi:[^\]]*\]")

ELF_MAGIC = b"\x7fELF"
MACHO_MAGICS = (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xfe\xed\xfa\xcf", b"\xfe\xed\xfa\xce",
                b"\xca\xfe\xba\xbe")


def find_library(path):
    """Returns the libqore in a build directory, or the path itself when it names a file"""
    if os.path.isfile(path):
        return path
    if not os.path.isdir(path):
        raise ValueError("%s: no such file or directory" % path)
    for name in sorted(os.listdir(path)):
        if re.match(r"libqore\.so(\.\d+)*$", name) and not os.path.islink(os.path.join(path, name)):
            return os.path.join(path, name)
    for name in sorted(os.listdir(path)):
        if re.match(r"libqore(\.\d+)*\.dylib$", name) and not os.path.islink(os.path.join(path, name)):
            return os.path.join(path, name)
    raise ValueError("no libqore found in %s" % path)


def object_format(lib):
    """Returns "elf" or "macho" for the format of the library"""
    with open(lib, "rb") as f:
        magic = f.read(4)
    if magic == ELF_MAGIC:
        return "elf"
    if magic in MACHO_MAGICS:
        return "macho"
    raise ValueError("%s: neither an ELF nor a Mach-O file" % lib)


def nm_command(fmt, lib):
    """Returns the nm command that lists the defined symbols that the library exports"""
    if fmt == "elf":
        return ["nm", "-D", "--defined-only", lib]
    return ["nm", "-gU", lib]


def parse_nm(output, fmt):
    """Returns the (mangled) names of the symbols in the output of nm_command(); a Mach-O name loses the underscore
    that the platform prefixes to every C and C++ name"""
    names = []
    for line in output.splitlines():
        fields = line.split()
        # "<address> <type> <name>"; an undefined symbol (no address) is not exported by the library
        if len(fields) < 3 or fields[1] in ("U", "u", "w", "v"):
            continue
        name = fields[2]
        if fmt == "macho" and name.startswith("_"):
            name = name[1:]
        # ELF symbol versions: "name@@VERSION"
        name = name.split("@", 1)[0]
        names.append(name)
    return names


def demangle(names):
    """Returns the demangled names, in the same order (c++filt leaves a name that is not mangled as it is)

    The names have no platform underscore (parse_nm() removes the one of Mach-O), so c++filt runs with -n
    (--no-strip-underscore): a c++filt that strips a leading underscore by default on its platform, as the
    LLVM-based c++filt of older Xcode toolchains does on macOS, would otherwise turn "_Z..." into "Z..." and leave
    every C++ name mangled, and the hooks among them would not be found.  GNU and LLVM c++filt both take -n.
    """
    if not names:
        return []
    cxxfilt = shutil.which("c++filt")
    if not cxxfilt:
        raise ValueError("c++filt not found: the C++ names of the export list cannot be read")
    out = subprocess.run([cxxfilt, "-n"], input="\n".join(names) + "\n", capture_output=True, text=True,
                         check=True).stdout
    result = out.splitlines()
    if len(result) != len(names):
        raise ValueError("c++filt returned %d names for %d" % (len(result), len(names)))
    return result


def qualified_name(sig):
    """Returns the qualified name of a demangled symbol, without template arguments, parameters, return type or
    qualifiers"""
    depth = 0
    out = []
    for ch in sig:
        if ch == "<":
            depth += 1
            continue
        if ch == ">":
            depth -= 1
            continue
        if depth == 0:
            if ch == "(":
                break
            out.append(ch)
    name = "".join(out).strip()
    # a return type of a template instance precedes the name
    return name.split(" ")[-1].lstrip("*&")


def template_arguments(sig):
    """Returns the text between the angle brackets of a demangled symbol, up to the parameters: the template arguments
    of the name and of the return type (a lambda argument has parentheses of its own, within the brackets)"""
    depth = 0
    out = []
    for ch in sig:
        if ch == "<":
            depth += 1
            if depth == 1:
                continue
        elif ch == ">":
            depth -= 1
            if depth == 0:
                # the groups of the name and of the return type are told apart
                out.append(" ")
        elif ch == "(" and depth == 0:
            break
        if depth > 0:
            out.append(ch)
    return "".join(out).strip()


def normalize(qname):
    """Returns the qualified name without the ABI tags and the inline namespace of the standard library, which differ
    between libc++ and libstdc++ ("std::__1::vector::push_back[abi:ne190102]" -> "std::vector::push_back")"""
    return STD_INLINE_NAMESPACE.sub("std::", ABI_TAG.sub("", qname))


def is_foreign(qname):
    """Returns true for a qualified name in a namespace of a library that libqore links in (llvm, std, __gnu_cxx): its
    names are not ours, whatever they are called (llvm::DbgVariableRecord, std::dbgX)"""
    return qname.split("::", 1)[0] in FOREIGN_NAMESPACES


def template_hook(sig):
    """Returns the qualified name of the first debug hook that a template argument of the symbol names (a debug-only
    class, or a lambda in a debug-only function), or None: an instance of a std template for such a type or lambda is
    exported by the library as the type is, although it is not named like a hook (std::vector<QoreDbgX>::resize).  An
    argument in a foreign namespace is not a hook (std::vector<llvm::DbgVariableRecord*>)"""
    for ident in IDENTIFIER.findall(template_arguments(sig)):
        if is_foreign(ident):
            continue
        parts = ident.split("::")
        if any(HOOK_CLASS.match(part) or HOOK_NAME.match(part) for part in parts):
            return ident
    return None


def hook_name(sig):
    """Returns the name to report for a demangled symbol that is a debug hook, else None: the qualified name of a hook,
    or that of a template instance with the hook it names ("std::vector::resize<QoreDbgX>"), without the ABI tags and
    the inline namespace of the standard library (see normalize())"""
    qname = normalize(qualified_name(sig))
    if is_hook(qname):
        return qname
    hook = template_hook(sig)
    if hook:
        return "%s<%s>" % (qname, hook)
    return None


def is_hook(qname):
    """Returns true for the qualified name of a debug hook: a function or variable of a hook name, or a member of a
    class of a debug hook"""
    if is_foreign(qname):
        return False
    parts = qname.split("::")
    return bool(HOOK_NAME.match(parts[-1])) or any(HOOK_CLASS.match(part) for part in parts[:-1]) \
        or (len(parts) == 1 and bool(HOOK_CLASS.match(parts[0])))


def is_allowlist_entry(name):
    """Returns true for the name of a debug hook, or of a template instance of a name with a debug hook as its
    argument ("std::vector::resize<QoreDbgX>")"""
    if is_hook(name):
        return True
    m = re.fullmatch(r"([^<>\s]+)<([^<>\s]+)>", name)
    return bool(m) and not is_foreign(m.group(2)) \
        and any(HOOK_CLASS.match(part) or HOOK_NAME.match(part) for part in m.group(2).split("::"))


def read_allowlist(path):
    names = set()
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            if " " in line or not is_allowlist_entry(line):
                raise ValueError("%s:%d: expected the qualified name of a debug hook: %r" % (path, n, line))
            if normalize(line) != line:
                # the reported names never have them: the entry would match nothing
                raise ValueError("%s:%d: write the name without the ABI tags and the inline namespace of the standard "
                                 "library: %r" % (path, n, normalize(line)))
            names.add(line)
    return names


def exported_hooks(lib):
    """Returns the sorted qualified names of the debug hooks that the library exports"""
    fmt = object_format(lib)
    out = subprocess.run(nm_command(fmt, lib), capture_output=True, text=True, check=True).stdout
    return sorted({q for q in map(hook_name, demangle(parse_nm(out, fmt))) if q})


def check(lib, allowlist):
    """Returns the sorted qualified names of the debug hooks that the library exports and the allowlist does not
    list"""
    return [name for name in exported_hooks(lib) if name not in allowlist]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("path", help="the build directory, or the library")
    parser.add_argument("--allowlist", default=DEFAULT_ALLOWLIST,
                        help="the debug hooks that are exported deliberately (default: %(default)s)")
    args = parser.parse_args(argv)
    try:
        lib = find_library(args.path)
        bad = check(lib, read_allowlist(args.allowlist))
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        print("check-libqore-exports: %s" % e, file=sys.stderr)
        return 2
    if bad:
        print("%s exports %d debug hook(s) that %s does not list; hide them with DLLLOCAL at the definition and at "
              "every declaration, or export them deliberately (extern \"C\" DLLEXPORT) and list them:"
              % (lib, len(bad), os.path.relpath(args.allowlist, ROOT)))
        for name in bad:
            print("  %s" % name)
        return 1
    print("%s: no debug hook is exported except the listed ones" % lib)
    return 0


if __name__ == "__main__":
    sys.exit(main())
