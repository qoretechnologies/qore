#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check that libqore exports no debug hook except the ones that are exported deliberately (qore#8546).

The debug builds of libqore define test hooks (functions and variables named qore_dbg_*, qore_rt_dbg_* and dbg_*)
that the debug functions of lib/ql_debug.cpp, the JIT and the tests use, and other debug-only code (the camelCase
methods QoreJIT::dbg*, the builtin function f_dbg_node_info, the QoreDbg* classes; qore#8563).  A hook that only libqore uses is hidden
(DLLLOCAL at its definition and at every declaration of it); one that code outside libqore calls (the native code that
the JIT and qcc generate, or a test program) is exported deliberately with extern "C" DLLEXPORT, and is listed in the
allowlist (examples/test/runner/libqore-exported-debug-hooks.txt by default).  This script reads the dynamic export
list of the built library (ELF: "nm -D --defined-only", Mach-O: "nm -gU"), demangles it with c++filt, and fails for
each exported symbol that is a debug hook (see is_hook()) and whose qualified name (without parameters) is not in the
allowlist.

A line of the allowlist is the qualified name of one symbol; "#" starts a comment.  An entry that the library does not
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
#: builtin functions f_dbg_x, and the camelCase methods dbgX)
HOOK_NAME = re.compile(r"^(qore_dbg_|qore_rt_dbg_|qore_intern_dbg_|dbg_|f_dbg_|dbg[A-Z])")

#: the names of classes and structs of debug hooks (QoreDbgX, DbgX), which a member of exports; the debugger's own
#: classes (QoreDebugProgram, ...) are not debug hooks
HOOK_CLASS = re.compile(r"^(Qore)?(AOT)?Dbg[A-Z]")

#: namespaces of the libraries that libqore links in: their names are not ours
FOREIGN_NAMESPACES = ("llvm", "std", "__gnu_cxx")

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
    """Returns the demangled names, in the same order (c++filt leaves a name that is not mangled as it is)"""
    if not names:
        return []
    cxxfilt = shutil.which("c++filt")
    if not cxxfilt:
        raise ValueError("c++filt not found: the C++ names of the export list cannot be read")
    out = subprocess.run([cxxfilt], input="\n".join(names) + "\n", capture_output=True, text=True, check=True).stdout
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


def is_hook(qname):
    """Returns true for the qualified name of a debug hook: a function or variable of a hook name, or a member of a
    class of a debug hook"""
    parts = qname.split("::")
    if parts[0] in FOREIGN_NAMESPACES:
        return False
    return bool(HOOK_NAME.match(parts[-1])) or any(HOOK_CLASS.match(part) for part in parts[:-1]) \
        or (len(parts) == 1 and bool(HOOK_CLASS.match(parts[0])))


def read_allowlist(path):
    names = set()
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            if " " in line or not is_hook(line):
                raise ValueError("%s:%d: expected the qualified name of a debug hook: %r" % (path, n, line))
            names.add(line)
    return names


def exported_hooks(lib):
    """Returns the sorted qualified names of the debug hooks that the library exports"""
    fmt = object_format(lib)
    out = subprocess.run(nm_command(fmt, lib), capture_output=True, text=True, check=True).stdout
    return sorted({q for q in map(qualified_name, demangle(parse_nm(out, fmt))) if is_hook(q)})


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
