#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check the stack frames of libqore's hot call path against the budgets of tools/stack-usage-budgets.txt.

A build configured with -DQORE_STACK_USAGE_REPORT=ON compiles libqore with -fstack-usage: the compiler writes the
frame size of every function into a .su file next to each object, and CMake writes the compiler and build type into
stack-usage-config.txt in the build directory.  This script reads both and fails when a function in the budget file
has a larger frame than its budget, or is not found in any .su file (it was renamed, or inlined into its callers,
whose budgets then have to be reviewed).

Every call of interpreted code (and every level of a recursion of it) puts one frame of each of these functions on
the thread's stack, so each byte of growth costs as many bytes as the recursion is deep; deep recursion on Alpine
(musl, 8 MB thread stacks) fails first.  Frame sizes depend on the compiler, its version and the optimization
level, the other compiler flags, the hardening options that the compiler enables by default and the C library's
headers: the budgets are calibrated for the compiler and its major version, the build type and its flags, the other
compiler flags (CMAKE_CXX_FLAGS), the hardening macros that the compiler predefines with them, link-time optimization
and the target (the compiler's -dumpmachine triple, which names the C library) named in the budget file, and are only
checked for a build that matches them all (unless --force is given: any other build is skipped if it is not a Release
build, such as one made with a multi-config generator, or one of a target or of a compiler and major version without
budgets, and fails as MISCALIBRATED otherwise).

Budgets exist for Release builds only (a budget file for another build type is an error); CI checks the budget file
of each Release build that it makes (qore#8725): tools/stack-usage-budgets.txt (x86_64-linux-gnu) in the build-perf
job, tools/stack-usage-budgets-aarch64-alpine-linux-musl.txt in the build-alpine-arm64 job (build.sh with
QORE_CI_STACK_CHECK=1) and tools/stack-usage-budgets-arm64-apple-darwin-clang<major>.txt in the test-macos job, while
tools/stack-usage-budgets-aarch64-linux-gnu.txt is for manual checks, not checked in CI.  The frames of debug builds,
whose code is not what users run, are not budgeted.
Per-level growth is covered by examples/test/qore/stack/recursion-frame-budget.qtest, which enforces the bytes per
level of a recursion of interpreted code: its debug budgets in the debug test jobs, its release budgets in
test-alpine-arm64 (the aarch64 musl Release build, which has no debug test job since qore#8725) and in test-perf
(x86_64).

The frame of a function is the largest of its records (all overloads; GCC records its .constprop and .isra clones,
which are alternatives to it, under its own name), which is all of its frame as long as GCC did not split it: a
function that partial inlining split into a head and a ".part" clone, which the head calls, has both frames on the
stack, and GCC records the clone in ways that cannot be attributed reliably.  So a budgeted function with a .part
clone in the object file's symbol table (objdump -t; .cold fragments, which share their function's frame, do not
count) fails the check as SPLIT: an unsplit function's frame is fully in its own record, and a split one is never
passed.  A SPLIT function needs a review: a budget for its head and part, or code that GCC does not split.  A function
that is only a branch to another one (identical code folding merged it, or it only forwards) fails as FOLDED, as it
runs in the other function's frame, and one with a "dynamic" record that is not "bounded" (alloca(), variable-length
arrays) as DYNAMIC.
Overloads of a function are charged the largest of their frames, not the sum: this assumes that an overload does not
call another, which the check verifies for direct calls (OVERLOAD-CALL: from an overload, its clones or its .cold
fragments to another overload or its clone, found by name, also in another object file; a tail call reuses the frame
and is allowed; a call through a pointer or another function is not found).
The check needs the object files (an error without them, unless --allow-no-symbols is given).  A function with
records but none in the symbol tables that were read fails as NO-SYMBOL, and one whose code cannot be disassembled as
NO-CODE, as the checks of its code would otherwise pass without examining any.

Clang (Apple clang on macOS) writes "file:line:mangled-name" records, which are demangled with c++filt, and makes no
.part clones, so SPLIT never applies to it; the object files of macOS are Mach-O, read with llvm-objdump (macOS's
objdump), whose symbol table has no sizes (a function ends where the next symbol of its section starts) and whose
relocations name mangled symbols with the platform's leading underscore.  The other checks (FOLDED, DYNAMIC,
OVERLOAD-CALL) apply to both compilers and object formats.

A target can have a budget file for each compiler and major version (tools/stack-usage-budgets-<target>-<compiler
and major version>.txt, ex: stack-usage-budgets-arm64-apple-darwin-clang21.txt); the file of the build's compiler and
major version is chosen, or else the first file of its target, which is then reported as not calibrated for it.  The
target is the compiler's -dumpmachine triple without the version of Darwin (arm64-apple-darwin27.2.0 is
arm64-apple-darwin).  When the build is a Release build of a target without a budget file (UNCALIBRATED-TARGET; the
default file, of another target, is not checked) or of a compiler and major version without budgets
(UNCALIBRATED-COMPILER), the check is SKIPPED, and the frames of the budgeted functions in this build are printed
as "stack-usage-frame: " lines (also with --frames): "check-stack-usage.py --make-budgets <log>" turns them, from a
CI job's log, into a budget file of that build's compiler, flags and target, with the margin rule of margin(): max(32,
the frame's 5% rounded up to a multiple of 16) bytes, 160 bytes for QoreIRInterpreter::execute.  A Release build of
the budgets' compiler and major version that differs from them in any other way fails as MISCALIBRATED, with its
frames, as a change of its flags must not turn the check off: also one compiled with another split of its single
compilation unit (SINGLE_COMPILATION_UNIT_SPLIT, which CMake writes as single-compilation-unit-split; a budget file
without the setting checks either, and a build configuration without the entry matches none with it).

usage: check-stack-usage.py [--budgets FILE] [--force] [--verbose] [--frames] [--skip-exit-code CODE] BUILD_DIR
       check-stack-usage.py --make-budgets LOG
exit status: 0 when every budget is met, the --skip-exit-code (default 0) when the build is not one the budgets are
for (skipped), 1 when a budget is exceeded or a function is missing, SPLIT, FOLDED, DYNAMIC, NO-SYMBOL, NO-CODE or has
an OVERLOAD-CALL, or the build is MISCALIBRATED, 2 for a usage or input error
"""

import argparse
import bisect
from pathlib import Path
import re
import shutil
import subprocess
import sys
import textwrap

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BUDGETS = ROOT / "tools" / "stack-usage-budgets.txt"
CONFIG_NAME = "stack-usage-config.txt"
# the prefix of the lines of the frames that --frames prints, which --make-budgets reads (from a CI job's log, whose
# lines can have a prefix of their own, such as GitLab's time stamps)
FRAME_TAG = "stack-usage-frame: "
# the margin of a budget over the frame that it is calibrated from: the frame's 5% rounded up to a multiple of 16
# bytes, and at least 32 bytes; QoreIRInterpreter::execute, the largest frame by far, has 160 bytes, less than the 528
# bytes of one array more.  The aarch64 budget files were made by hand with about 5%: for QoreFunction::evalFunction
# and QoreFunction::evalFunctionTmpArgs (992 and 1008 bytes) they have 48 bytes, this rule 64
MARGIN_MIN = 32
MARGIN_PERCENT = 5
MARGIN_STEP = 16
SPECIAL_MARGINS = {"QoreIRInterpreter::execute": 160}


class InputError(Exception):
    pass


def parse_budgets(text, name="<budgets>"):
    """Parses a budget file.

    Returns (settings, budgets): settings are the "@key value" lines (compiler, build-type, target and the optional
    compiler-version, build-type-flags, cxx-flags, hardening, ipo and single-compilation-unit-split), budgets a list of
    (function, bytes, line number) in file order.  Blank lines and lines starting with # are ignored.
    """
    settings = {}
    budgets = []
    seen = set()
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("@"):
            parts = line[1:].split(None, 1)
            if len(parts) != 2:
                raise InputError("%s:%d: a setting needs a value: %r" % (name, lineno, raw))
            settings[parts[0]] = parts[1].strip()
            continue
        parts = line.split()
        if len(parts) != 2 or not parts[0].isdigit():
            raise InputError("%s:%d: expected '<bytes> <qualified function name>': %r" % (name, lineno, raw))
        func = parts[1]
        if not re.fullmatch(r"[A-Za-z_~][A-Za-z0-9_:~]*", func):
            raise InputError("%s:%d: not a qualified function name: %r" % (name, lineno, func))
        if func in seen:
            raise InputError("%s:%d: duplicate budget for %s" % (name, lineno, func))
        seen.add(func)
        budgets.append((func, int(parts[0]), lineno))
    for key in ("compiler", "build-type", "target"):
        if key not in settings:
            raise InputError("%s: missing setting @%s" % (name, key))
    if "single-compilation-unit-split" in settings and settings["single-compilation-unit-split"] not in ("0", "1"):
        raise InputError("%s: @single-compilation-unit-split %s: 0 or 1 (whether the budgets are for libqore compiled "
            "as a split single compilation unit, SINGLE_COMPILATION_UNIT_SPLIT)" % (name,
            settings["single-compilation-unit-split"]))
    if settings["build-type"].lower() != "release":
        raise InputError("%s: @build-type %s: frame budgets are calibrated for Release builds only" % (name,
            settings["build-type"]))
    return settings, budgets


def normalize_target(target):
    """Returns the target triple without the version of Darwin, which the -dumpmachine triple of the compilers of
    macOS names (arm64-apple-darwin27.2.0 is arm64-apple-darwin): the frames do not depend on it"""
    return re.sub(r"(-darwin)[0-9.]+$", r"\1", target or "")


def compiler_major(version):
    """Returns the major version of a compiler version ("21" for "21.0.0")"""
    return (version or "").split(".")[0]


def margin(func, frame):
    """Returns the margin of the budget of func over its frame: max(32, its 5% rounded up to a multiple of 16) bytes,
    or that of SPECIAL_MARGINS (see MARGIN_MIN)"""
    if func in SPECIAL_MARGINS:
        return SPECIAL_MARGINS[func]
    step = -(-frame * MARGIN_PERCENT // (100 * MARGIN_STEP)) * MARGIN_STEP
    return max(MARGIN_MIN, step)


def parse_config(text):
    """Parses stack-usage-config.txt (key=value lines written by CMake)."""
    config = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        config[key.strip()] = value.strip()
    return config


def parse_su_line(line):
    """Parses one line of a .su file: returns (signature, bytes, location) or None for a line that is not a frame
    record; the location is the "file:line:col" of the function's definition.

    GCC writes "file:line:col:signature<TAB>bytes<TAB>qualifiers", Clang "file:line:mangled-name<TAB>bytes<TAB>
    qualifiers" (Apple clang 21: without the column; the name is demangled by collect_frames()).
    """
    fields = line.rstrip("\n").split("\t")
    if len(fields) < 2 or not fields[1].strip().isdigit():
        return None
    # the signature follows the location (file, line and, with GCC, column); a signature has colons of its own (A::f)
    match = re.match(r"^(.*?:\d+(?::\d+)?):(.*)$", fields[0])
    if match:
        return match.group(2), int(fields[1]), match.group(1)
    return fields[0], int(fields[1]), ""


def su_line_dynamic(line):
    """True if a .su record is "dynamic" without "bounded": the function allocates stack of a size known only at run
    time (alloca(), variable-length arrays), which its record does not include"""
    fields = line.rstrip("\n").split("\t")
    return len(fields) > 2 and "dynamic" in fields[2].split(",") and "bounded" not in fields[2].split(",")


def is_part_clone(signature):
    """True for the record of a ".part" clone made by partial inlining: GCC names it only by a number and its
    parameters ("0(int)"), at the location of the function it was split from."""
    return re.match(r"^\d+\(", signature) is not None


def match_params(func, signature):
    """Returns the parameter list of func in signature, or None; see match_signature()."""
    m = match_signature(func, signature)
    return m[0] if m else None


def match_signature(func, signature):
    """Returns (parameter list, qualifiers) of func in signature, or None if signature is not the frame of func itself.

    func is a qualified name; it must not be preceded by an identifier character or a scope (so that A::f matches
    neither XA::f nor B::A::f), and may be followed by ABI tags and template arguments (as nm names functions:
    "A::f[abi:cxx11](int)", "A::f<int>(int)"), then by its parameter list and nothing but qualifiers, the template
    arguments that GCC's .su records give ("[with T = int]") and clone suffixes (so that a lambda or local class
    inside func, which GCC names "A::f(...)::<lambda()>", is not func).  A record without parameters (as Clang may
    write it) that names the function exactly has the parameter list ""."""
    if signature.strip() == func:
        return "", ""
    pattern = r"(?<![A-Za-z0-9_:])" + re.escape(func) + r"(?=[(<\[])"
    for m in re.finditer(pattern, signature):
        i = m.end()
        # skip ABI tags and template arguments
        ok = True
        while i < len(signature) and signature[i] != "(":
            if signature.startswith("[abi:", i):
                end = signature.find("]", i)
                if end < 0:
                    ok = False
                    break
                i = end + 1
            elif signature[i] == "<":
                depth = 0
                while i < len(signature):
                    if signature[i] == "<":
                        depth += 1
                    elif signature[i] == ">":
                        depth -= 1
                        if not depth:
                            i += 1
                            break
                    i += 1
                if depth:
                    ok = False
                    break
            else:
                ok = False
                break
        if not ok or i >= len(signature):
            continue
        # find the end of the parameter list
        start = i + 1
        depth = 1
        i = start
        while i < len(signature) and depth:
            if signature[i] == "(":
                depth += 1
            elif signature[i] == ")":
                depth -= 1
            i += 1
        if depth:
            continue
        rest = re.sub(r"\[(clone|with) [^\]]*\]", "", signature[i:])
        if re.fullmatch(r"(\s*(const|volatile|noexcept|&&|&))*\s*", rest):
            return " ".join(signature[start:i - 1].split()), " ".join(rest.split())
    return None


def matches(func, signature):
    """True if signature is the frame of func itself, also with the template arguments of its scopes (as .su records
    write the members of class templates: "int S<T>::h(int) [with T = int]") ignored; see match_params()."""
    # most records do not even contain the function's own name
    if func.rsplit("::", 1)[-1] not in signature:
        return False
    return match_params(func, signature) is not None or match_params(func, strip_templates(signature)) is not None


def is_mangled(name):
    """True for a mangled C++ name, as Clang's records and llvm-objdump's relocations give them ("_Z..."; Mach-O
    relocations with the platform's underscore before it: "__Z...")"""
    return name.startswith("_Z") or name.startswith("__Z")


def demangle(names, cache=None):
    """Returns {name: demangled name} for names (C++ names mangled with or without the platform's underscore, other
    names as they are), with c++filt (GNU or LLVM), and "(anonymous namespace)" written as GCC's records write it
    ("{anonymous}").  Raises InputError if a name needs c++filt and there is none."""
    cache = cache if cache is not None else {}
    todo = sorted(set(n for n in names if n not in cache and is_mangled(n)))
    for n in names:
        if n not in cache and not is_mangled(n):
            cache[n] = n
    if todo:
        if not shutil.which("c++filt"):
            raise InputError("c++filt is needed to demangle the names of %s and others" % todo[0])
        # the Mach-O underscore is removed here, so that c++filt -n (no underscore stripping, in GNU and LLVM c++filt)
        # demangles both forms
        plain = [n[1:] if n.startswith("__Z") else n for n in todo]
        try:
            out = subprocess.run(["c++filt", "-n"], input="\n".join(plain) + "\n", stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout.splitlines()
        except (OSError, subprocess.CalledProcessError) as e:
            raise InputError("c++filt failed: %s" % e)
        if len(out) != len(todo):
            raise InputError("c++filt gave %d names for %d" % (len(out), len(todo)))
        for n, d in zip(todo, out):
            cache[n] = d.strip().replace("(anonymous namespace)", "{anonymous}")
    return {n: cache[n] for n in names}


class Symbol:
    """A function defined in an object file: its name as objdump -C writes it, its section, address and size, and
    its object file"""

    def __init__(self, name, section=None, address=None, size=None, obj=None):
        name = re.sub(r"^\.hidden ", "", name)
        self.name = name.replace("(anonymous namespace)", "{anonymous}")
        self.section = section
        self.address = address
        self.size = size
        self.obj = obj
        # a .cold fragment of a function shares its frame and has no record of its own
        self.is_cold = "[clone .cold" in name
        self.is_part = "[clone .part." in name and not self.is_cold

    def __repr__(self):
        return self.name

    def overload(self):
        """Returns the name without its clone suffix: the overload (function and parameters) that it is or is a clone
        of"""
        return re.sub(r"\s*\[clone [^\]]*\]", "", self.name).strip()

    def function(self):
        """Returns the qualified name of the function without template arguments and ABI tags, or None"""
        if not hasattr(self, "_function"):
            name = symbol_function(self.name)
            self._function = strip_templates(name) if name is not None else None
        return self._function


def object_functions(su_path, cache):
    """Returns the functions of the object file of a .su file by qualified name (see Symbol.function()), or None"""
    key = ("functions", su_path)
    if key not in cache:
        symbols = object_symbols(su_path, cache)
        rv = None
        if symbols is not None:
            rv = {}
            for sym in symbols:
                rv.setdefault(sym.function(), []).append(sym)
        cache[key] = rv
    return cache[key]


def object_symbols(su_path, cache):
    """Returns the functions (Symbol) defined in the object file of a .su file, or None if they cannot be read (no
    object file, as when a build removed it, or no objdump)."""
    obj = su_path.with_suffix(".o") if su_path else None
    if obj in cache:
        return cache[obj]
    rv = None
    if obj and obj.exists() and shutil.which("objdump"):
        try:
            out = subprocess.run(["objdump", "-t", "-C", str(obj)], stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout
            if "file format mach-o" in out:
                headers = subprocess.run(["objdump", "-h", str(obj)], stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout
                # the mangled names, for prefetch_disassembly(): the same lines without -C
                mangled = subprocess.run(["objdump", "-t", str(obj)], stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout
                rv = macho_symbols(out, headers, obj, mangled)
            else:
                rv = elf_symbols(out, obj)
        except (OSError, subprocess.CalledProcessError):
            rv = None
    cache[obj] = rv
    return rv


def elf_symbols(out, obj=None):
    """Returns the functions of the symbol table of an ELF object file (GNU objdump -t -C: "address flags
    section<TAB>size name" lines)"""
    rv = []
    for line in out.splitlines():
        m = re.match(r"^([0-9a-fA-F]+) (.{7}) (\S+)\t([0-9a-fA-F]+) +(.*)$", line)
        if m and "F" in m.group(2):
            rv.append(Symbol(m.group(5), m.group(3), int(m.group(1), 16), int(m.group(4), 16), obj))
    return rv


def macho_symbols(out, headers, obj=None, mangled=None):
    """Returns the functions of the symbol table of a Mach-O object file (llvm-objdump -t -C: "address flags
    segment,section name" lines, without sizes): a function ends where the next symbol of its section starts, or at
    the end of the section (llvm-objdump -h: "index name size address type").  The assembler's labels of the start of
    a section (ltmp0, ...) are not functions."""
    ends = {}
    for line in headers.splitlines():
        m = re.match(r"^\s*\d+\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)", line)
        if m:
            ends[m.group(1)] = int(m.group(3), 16) + int(m.group(2), 16)
    # the mangled name of each line of the symbol table (objdump -t without -C gives the same lines)
    out_lines = out.splitlines()
    mangled_lines = mangled.splitlines() if mangled is not None else []
    if len(mangled_lines) != len(out_lines):
        mangled_lines = [None] * len(out_lines)
    starts = {}
    funcs = []
    for line, mline in zip(out_lines, mangled_lines):
        m = re.match(r"^([0-9a-fA-F]+) (.{7}) (\S+,\S+) (.*)$", line)
        if not m:
            continue
        address = int(m.group(1), 16)
        starts.setdefault(m.group(3), set()).add(address)
        if "F" in m.group(2) and not re.match(r"^ltmp\d+$", m.group(4)):
            mm = re.match(r"^([0-9a-fA-F]+) .{7} \S+,\S+ (?:\.hidden )?(\S+)$", mline) if mline else None
            funcs.append((m.group(4), m.group(3), address, mm.group(2) if mm and int(mm.group(1), 16) == address
                else None))
    # the start addresses of each section in order, to find the next one with bisect
    starts = {section: sorted(addresses) for section, addresses in starts.items()}
    rv = []
    for name, section, address, mname in funcs:
        i = bisect.bisect_right(starts[section], address)
        end = starts[section][i] if i < len(starts[section]) else ends.get(section.split(",", 1)[1])
        sym = Symbol(name, section, address, end - address if end is not None else None, obj)
        sym.mangled = mname
        rv.append(sym)
    return rv


def disassemble(sym, cache):
    """Returns the instructions of a function as a list of (mnemonic, operands, branch target or None), the target
    being the demangled name of the function a branch or call goes to (from its relocation, or from objdump's
    "<name>" for one the assembler resolved); or None if the object file cannot be disassembled.  Padding and branch
    target markers (endbr64 on x86_64, bti and paciasp on aarch64) are left out."""
    # addresses are offsets in their sections (with -ffunction-sections, every function is at 0 in its own)
    key = ("disassembly", sym.obj, sym.section, sym.address)
    if key in cache:
        return cache[key]
    rv = None
    if sym.obj is not None and sym.size and shutil.which("objdump"):
        try:
            # llvm-objdump names a Mach-O section by its name without the segment ("__TEXT,__text" is "__text")
            section = sym.section.split(",", 1)[1] if "," in sym.section else sym.section
            out = subprocess.run(["objdump", "-dr", "-C", "--no-show-raw-insn", "-j", section,
                "--start-address=%d" % sym.address, "--stop-address=%d" % (sym.address + sym.size), str(sym.obj)],
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout
            rv = parse_disassembly(out.splitlines(), sym.obj, cache)
        except (OSError, subprocess.CalledProcessError):
            rv = None
    cache[key] = rv
    return rv


def prefetch_disassembly(symbols, cache):
    """Disassembles the functions (Symbol) of a Mach-O object file with one run of llvm-objdump
    (--disassemble-symbols), as each run reads the relocations of the whole object file, which takes about a second
    for libqore's single compilation unit; disassemble() then finds them in the cache.  Functions of other object
    files, or without a mangled name, are left to disassemble()."""
    todo = [sym for sym in symbols if sym.obj is not None and getattr(sym, "mangled", None) and sym.size
        and ("disassembly", sym.obj, sym.section, sym.address) not in cache]
    if not todo or not shutil.which("objdump"):
        return
    for obj in sorted(set(sym.obj for sym in todo), key=str):
        syms = [sym for sym in todo if sym.obj == obj]
        names = sorted(set(sym.mangled for sym in syms))
        try:
            # by mangled names, without -C (with it, llvm-objdump takes demangled names, which have commas)
            out = subprocess.run(["objdump", "-dr", "--no-show-raw-insn",
                "--disassemble-symbols=" + ",".join(names), str(obj)], stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL, universal_newlines=True, check=True).stdout
        except (OSError, subprocess.CalledProcessError):
            continue
        # the instructions of each function follow the line of its address and name ("<name>:")
        by_address = {}
        current = None
        for line in out.splitlines():
            m = re.match(r"^([0-9a-fA-F]+) <.*>:\s*$", line)
            if m:
                current = by_address.setdefault(int(m.group(1), 16), [])
            elif current is not None:
                current.append(line)
        for sym in syms:
            if sym.address in by_address:
                cache[("disassembly", sym.obj, sym.section, sym.address)] = parse_disassembly(
                    by_address[sym.address], obj, cache)


def parse_disassembly(lines, obj, cache):
    """Returns the instructions of objdump -dr output lines as disassemble() does"""
    # the mangled names that llvm-objdump gives (relocations; branch targets without -C), demangled at once
    names = []
    for line in lines:
        m = re.search(r"(?:\s|<)(_{1,2}Z[A-Za-z0-9_$.]*)", line)
        if m:
            names.append(m.group(1))
    if names:
        demangle(names, cache.setdefault("demangled", {}))
    rv = []
    for line in lines:
        # the relocations of ELF (R_...) and of Mach-O (ARM64_RELOC_..., X86_64_RELOC_...)
        m = re.match(r"^\s*[0-9a-f]+:\s+(R_\S+|ARM64_RELOC_\S+|X86_64_RELOC_\S+)\s+(.*?)([+-]0x[0-9a-f]+)?$", line)
        if m:
            # the relocation of the instruction before it names its target
            if rv:
                rv[-1] = (rv[-1][0], rv[-1][1], relocation_target(obj, m.group(1), m.group(2),
                    int(m.group(3), 16) if m.group(3) else 0, cache))
            continue
        m = re.match(r"^\s*[0-9a-f]+:\s+([a-z][a-z0-9.]*)\s*(.*)$", line)
        if not m or m.group(1) in ("endbr64", "endbr32", "bti", "paciasp", "hint") or m.group(1).startswith("nop"):
            continue
        target = re.search(r"<(.*?)(\+0x[0-9a-f]+)?>\s*$", m.group(2))
        # llvm-objdump names the address of a branch that a relocation resolves by the label before it (the start of
        # the section, "ltmp0", or the function itself); the relocation that follows gives the target
        if target and re.match(r"^ltmp\d+$", target.group(1)):
            target = None
        name = target.group(1) if target else None
        # without -C, llvm-objdump names the functions by their mangled names
        if name and is_mangled(name):
            name = demangle([name], cache.setdefault("demangled", {}))[name]
        rv.append((m.group(1), m.group(2), name.replace("(anonymous namespace)", "{anonymous}") if name else None))
    return rv


def relocation_target(obj, rtype, name, addend, cache):
    """Returns the demangled name of the function that a relocation of a branch or call in obj refers to.  A
    relocation against a section (a call of a local function with -ffunction-sections, or one that the assembler
    resolved to its section) is resolved with the object file's symbol table: the function at the section offset
    that it refers to (the addend, plus the 4 bytes that an x86_64 PC-relative relocation subtracts)."""
    if name.startswith("."):
        offset = addend + (4 if rtype in ("R_X86_64_PC32", "R_X86_64_PLT32") else 0)
        found = [sym for sym in cache.get(obj) or () if sym.section == name and sym.address == offset]
        if found:
            found.sort(key=lambda sym: (sym.is_cold, "[clone " in sym.name))
            return found[0].name
        return "%s+0x%x" % (name, offset)
    # llvm-objdump does not demangle the symbols of relocations
    if is_mangled(name):
        return demangle([name], cache.setdefault("demangled", {}))[name]
    return name.replace("(anonymous namespace)", "{anonymous}")


# x86_64 and aarch64 mnemonics of an unconditional direct branch and of a call
BRANCHES = ("jmp", "jmpq", "b")
CALLS = ("call", "callq", "bl")

# the functions that profiling (-pg, -mfentry) calls at the start of every function
PROFILING_CALLS = ("__fentry__", "mcount", "_mcount", "__mcount")

# the largest function that is examined as a wrapper: a branch to another function, with an endbr64 (x86_64) or bti
# (aarch64) before it, and the padding of -fpatchable-function-entry or a profiling call (-pg -mfentry, x86_64); the
# disassembly decides
WRAPPER_MAX_SIZE = 64


def wrapper_target(sym, cache):
    """Returns the function that sym only branches to, or None: a wrapper that identical code folding left of a
    function merged into an identical one ("endbr64; jmp f" on x86_64, "bti c; b f" on aarch64), or a function that
    only forwards to another"""
    if sym.size is None or sym.size > WRAPPER_MAX_SIZE:
        return None
    insns = [i for i in disassemble(sym, cache) or () if not (i[0] in CALLS and i[2] in PROFILING_CALLS)]
    # with a profiling call, x86_64 aligns the stack for it and restores it before the branch
    if len(insns) == 3 and re.match(r"^sub\s*$", insns[0][0]) and insns[1][0] == "add" \
            and re.match(r"^\$0x[0-9a-f]+,%rsp$", insns[0][1]) and insns[0][1] == insns[1][1]:
        insns = insns[2:]
    if len(insns) != 1 or insns[0][0] not in BRANCHES:
        return None
    return insns[0][2] or insns[0][1]


def overload_call(func, symbols, cache):
    """Returns (caller, callee) if one overload of func calls another (not as a tail call, which reuses the caller's
    frame): both frames are then on the stack, while the check charges only the larger; or None.  symbols are the
    functions of func in an object file.  The callers are its overloads, their .constprop and .isra clones and their
    .cold fragments; a callee is any function of the same name with other parameters, a clone of it included (a call
    of another function, or of a function in another object file, is found by its name; a .part clone is not a
    callee here, as SPLIT fails the function).  A call through a pointer or another function is not found."""
    for sym in symbols:
        if sym.is_part:
            continue
        for mnemonic, _, target in disassemble(sym, cache) or ():
            if mnemonic not in CALLS or not target:
                continue
            callee = Symbol(target)
            if callee.is_part or callee.function() != func or callee.overload() == sym.overload():
                continue
            return sym.overload(), target
    return None


def symbol_function(name):
    """Returns the qualified name of the function of a symbol name as objdump -C writes it, without its return type
    (which template instances have), template arguments, ABI tags, parameters, qualifiers and clone suffixes, or
    None if it cannot be determined."""
    name = re.sub(r"\s*\[clone [^\]]*\]", "", name).strip()
    # the parameter list: the last top-level parenthesis
    depth = 0
    end = None
    for i in range(len(name) - 1, -1, -1):
        c = name[i]
        if c == ")":
            if not depth:
                end = i
            depth += 1
        elif c == "(":
            depth -= 1
            if not depth and end is not None:
                head = name[:i]
                break
    else:
        return None
    # ABI tags and template arguments at the end of the name
    while True:
        h = re.sub(r"\[abi:[^\]]*\]$", "", head)
        if h.endswith(">"):
            depth = 0
            for j in range(len(h) - 1, -1, -1):
                if h[j] == ">":
                    depth += 1
                elif h[j] == "<":
                    depth -= 1
                    if not depth:
                        h = h[:j]
                        break
        if h == head:
            break
        head = h
    # a return type before the name (template instances): the last top-level space
    depth = 0
    for j in range(len(head) - 1, -1, -1):
        c = head[j]
        if c in ">)":
            depth += 1
        elif c in "<(":
            depth -= 1
        elif c == " " and not depth:
            return head[j + 1:]
    return head


def collect_frames(build_dir):
    """Returns a list of (signature, bytes, .su path, location, dynamic) for every frame record under build_dir."""
    frames = []
    for path in sorted(Path(build_dir).rglob("*.su")):
        try:
            text = path.read_text(errors="replace")
        except OSError as e:
            raise InputError("cannot read %s: %s" % (path, e))
        for line in text.splitlines():
            rec = parse_su_line(line)
            if rec:
                frames.append((rec[0], rec[1], path, rec[2], su_line_dynamic(line)))
    # Clang's records name the functions by their mangled names
    names = demangle([f[0] for f in frames])
    return [(names[f[0]],) + f[1:] for f in frames]


def strip_templates(name):
    """Returns a qualified name without the template arguments of any of its scopes and without ABI tags"""
    name = re.sub(r"\[abi:[^\]]*\]", "", name)
    out = ""
    depth = 0
    for i, c in enumerate(name):
        # "operator<" and "operator<<" are names, not template arguments
        if c == "<" and not re.search(r"operator\s*<*$", name[max(0, i - 16):i]):
            depth += 1
        elif c == ">" and depth:
            depth -= 1
        elif not depth:
            out += c
    return out


def split_function(func, symbol):
    """True if symbol, a function of the symbol table (objdump -C), is a .part clone of func (partial inlining), in
    any overload or template instance (template arguments of every scope and ABI tags are ignored); .cold fragments
    are not clones of their own"""
    return symbol.is_part and symbol.function() == func


def check(budgets, frames):
    """Checks frames against budgets: returns a list of (func, budget, frame or None, signature or None, .part clone
    or None, (status, detail) or None).

    frames are (signature, bytes, path, location[, dynamic]) records.  The frame of a budgeted function is the largest
    of its records (all overloads; GCC records its .constprop and .isra clones, which are alternatives to it, under its
    own name).  It fails the check
    - as SPLIT if the object file's symbol table (objdump -t) has a .part clone of the function (partial inlining; not
      a .cold fragment): its head and clone are both on the stack, and GCC records the clone in ways that cannot be
      attributed reliably (as "0(...)", under the function's name, or once for several functions whose clones
      identical code folding merged); the clone is returned;
    - as FOLDED if the function is only a branch to another function (identical code folding merged it into an
      identical one, or it only forwards to it), as it runs in that function's frame, which its own record does not
      show (not when that function is another overload of the same one, whose frame is charged already);
    - as DYNAMIC if one of its records is "dynamic" but not "bounded" (stack of a size known only at run time, which
      the record does not include);
    - as OVERLOAD-CALL if one of its overloads (a clone or .cold fragment of it included) calls another overload or
      a clone of one (other than as a tail call): both frames are on the stack, while the function is charged only
      the larger.
    Overloads are charged the largest frame, not the sum, on the assumption that an overload does not call another
    one; OVERLOAD-CALL finds direct calls, not a call through another function (which a recursion of interpreted
    code does not make between overloads of the per-call path)."""
    sym_cache = {}
    paths = sorted(set(f[2] for f in frames), key=str)
    # the functions of the budgets in each Mach-O object file, disassembled at once
    for path in paths:
        functions = object_functions(path, sym_cache) or {}
        prefetch_disassembly([sym for func, _, _ in budgets for sym in functions.get(func, ())], sym_cache)
    results = []
    for func, budget, _ in budgets:
        worst = None
        worst_sig = None
        split = None
        problem = None
        for f in frames:
            signature, size, path, location = f[:4]
            if is_part_clone(signature) or not matches(func, signature):
                continue
            if len(f) > 4 and f[4] and not problem:
                problem = ("DYNAMIC", "%s allocates stack of a size known only at run time (its record %r is "
                    "\"dynamic\" but not \"bounded\"), which the record does not include" % (func, signature))
            if worst is None or size > worst:
                worst = size
                worst_sig = signature
        # a function with records must have a symbol with code when the symbol tables of its records' object files
        # were read (with --allow-no-symbols, one that cannot be read leaves only its records to check): else the
        # checks of its code would pass without examining any (a symbol table that was not understood, an empty
        # disassembly)
        tables = [object_functions(path, sym_cache) for path in set(f[2] for f in frames
            if not is_part_clone(f[0]) and matches(func, f[0]))]
        found = 0
        for path in paths:
            symbols = (object_functions(path, sym_cache) or {}).get(func, ())
            found += len(symbols)
            for sym in symbols:
                if not problem and not sym.is_part and not disassemble(sym, sym_cache):
                    problem = ("NO-CODE", "the code of %s (%s in %s) cannot be disassembled, so it cannot be checked "
                        "for being folded or calling an overload" % (func, sym.name, sym.obj))
                if split_function(func, sym):
                    split = split or sym.name
                elif not problem and not sym.is_cold and "[clone " not in sym.name:
                    target = wrapper_target(sym, sym_cache)
                    name = (Symbol(target).function() or target) if target else None
                    # an overload that only forwards to another overload of the function runs in a frame that is
                    # already charged (the largest of its records)
                    if target and name != func:
                        problem = ("FOLDED", "%s runs entirely in the frame of %s (merged into it by identical code "
                            "folding, or a function that only forwards to it); budget %s or make the bodies differ"
                            % (func, target, name))
            call = None if problem else overload_call(func, symbols, sym_cache)
            if call:
                problem = ("OVERLOAD-CALL", "%s calls %s: both frames are on the stack, while the budget is checked "
                    "against the larger; budget the sum or avoid the call" % call)
        if worst is not None and not found and not problem and tables and None not in tables:
            problem = ("NO-SYMBOL", "%s has frame records but no function in the symbol tables of the object files, "
                "so its code cannot be checked for being split, folded or calling an overload" % func)
        results.append((func, budget, worst, worst_sig, split, problem))
    return results


def missing_symbols(budgets, frames):
    """Returns the .su files with records of budgeted functions whose object file's symbol table cannot be read (no
    object file, or no objdump)"""
    cache = {}
    paths = set(f[2] for f in frames if any(matches(func, f[0]) for func, _, _ in budgets))
    return sorted(str(path) for path in paths if object_symbols(path, cache) is None)


def flags_match(calibrated, actual):
    """True if two flag strings have the same flags, in any order."""
    return sorted(calibrated.split()) == sorted(actual.split())


def compiler_mismatch(settings, config):
    """Returns why the budgets are not those of the compiler and major version of the build that config describes,
    or None if they are.  As select_budgets() chooses the budget file of the build's compiler and major version when
    its target has one, this is a build that no budget file is calibrated for yet (UNCALIBRATED-COMPILER)."""
    compiler = config.get("compiler", "?")
    if compiler.lower() != settings["compiler"].lower():
        return "compiler %s, budgets for %s" % (compiler, settings["compiler"])
    version = config.get("compiler-version", "?")
    calibrated_version = settings.get("compiler-version")
    if calibrated_version and compiler_major(version) != compiler_major(calibrated_version):
        return "the budgets are for %s %s (%s), the build's compiler is %s %s" % (settings["compiler"],
            compiler_major(calibrated_version), calibrated_version, compiler, version)
    return None


def calibration_mismatch(settings, config):
    """Returns why the budgets do not apply to the build that config describes, or None if they do."""
    mismatch = compiler_mismatch(settings, config)
    if mismatch:
        return mismatch
    build_type = config.get("build-type", "?")
    if build_type.lower() != settings["build-type"].lower():
        return "build type %s, budgets for %s" % (build_type, settings["build-type"])
    target = config.get("target", "?")
    if normalize_target(target) != normalize_target(settings["target"]):
        return "target %s, budgets for %s" % (target, settings["target"])
    for key in ("build-type-flags", "cxx-flags", "hardening"):
        if key in settings and not flags_match(settings[key], config.get(key, "")):
            return "%s %r, budgets for %r" % (key, config.get(key, ""), settings[key])
    if "ipo" in settings and config.get("ipo", "") != settings["ipo"]:
        return "link-time optimization (ipo) %r, budgets for %r" % (config.get("ipo", ""), settings["ipo"])
    # a configuration written before the entry existed describes a single compilation unit, as CI builds libqore
    if config.get("single-compilation-unit", "1") != "1":
        return ("libqore is not built as a single compilation unit (SINGLE_COMPILATION_UNIT=OFF or "
            "SINGLE_COMPILATION_UNIT_CHUNKS > 1), budgets for a single compilation unit")
    # the split of the single compilation unit (SINGLE_COMPILATION_UNIT_SPLIT: the interpreter's call path and the rest
    # as two units) changes what GCC inlines into the budgeted functions; budgets without the setting were made before
    # it was recorded and check either build, and a configuration without the entry, written before CMake wrote it,
    # matches none that have it
    if "single-compilation-unit-split" in settings \
            and config.get("single-compilation-unit-split", "") != settings["single-compilation-unit-split"]:
        actual = config.get("single-compilation-unit-split", "")
        return "single-compilation-unit-split %r, budgets for %r%s" % (actual,
            settings["single-compilation-unit-split"], "" if actual else " (the build's configuration does not "
            "record it: reconfigure the build)")
    return None


def target_budgets(target, directory=None):
    """Returns (path, settings) of the stack-usage-budgets*.txt files in directory (tools/) whose @target is target
    (without the version of Darwin), in the order of their names.  Raises InputError if one of the files cannot be
    read or parsed: it may be the file of the target, whose build would otherwise be skipped as UNCALIBRATED-TARGET."""
    directory = Path(directory) if directory else DEFAULT_BUDGETS.parent
    found = []
    for path in sorted(directory.glob("stack-usage-budgets*.txt")):
        try:
            text = path.read_text()
        except OSError as e:
            raise InputError("cannot read %s: %s" % (path, e))
        settings, _ = parse_budgets(text, str(path))
        if normalize_target(settings.get("target")) == normalize_target(target):
            found.append((path, settings))
    return found


def select_budgets(target, directory=None, compiler=None, version=None):
    """Returns the budget file of a target: of the stack-usage-budgets*.txt files in directory (tools/) whose @target
    is target (without the version of Darwin), the one of the compiler and its major version if there is one, else the
    first (which the build is then reported to be not calibrated for); or the default file if the target has none
    (which a build for it is not calibrated for: UNCALIBRATED-TARGET)."""
    found = target_budgets(target, directory)
    for path, settings in found:
        if compiler is not None and settings["compiler"].lower() == compiler.lower() \
                and compiler_major(settings.get("compiler-version", version)) == compiler_major(version):
            return path
    return found[0][0] if found else DEFAULT_BUDGETS


def frame_lines(config, results):
    """Returns the frames of the budgeted functions in this build as the lines of a budget file without margins, each
    with FRAME_TAG before it: the settings of the build (config), then "<bytes> <function>" in the order of the budget
    file, or "# <STATUS> <function>: <why>" for one whose frame cannot be budgeted (missing, split, folded, dynamic or
    calling an overload).  make_budgets() reads them."""
    lines = ["@compiler %s" % config.get("compiler", "?"), "@compiler-version %s" % config.get("compiler-version", "?"),
        "@build-type %s" % config.get("build-type", "?"),
        "@build-type-flags %s" % config.get("build-type-flags", ""), "@cxx-flags %s" % config.get("cxx-flags", ""),
        "@hardening %s" % config.get("hardening", ""), "@ipo %s" % config.get("ipo", "0"),
        "@single-compilation-unit-split %s" % config.get("single-compilation-unit-split", ""),
        "@target %s" % normalize_target(config.get("target", "?"))]
    # an empty setting has no value, which a budget file does not allow: it is left out
    lines = [line for line in lines if len(line.split(None, 1)) == 2]
    for func, _, worst, _, split, problem in results:
        if problem:
            lines.append("# %s %s: %s" % (problem[0], func, problem[1]))
        elif split:
            lines.append("# SPLIT %s: %s" % (func, split))
        elif worst is None:
            lines.append("# MISSING %s" % func)
        else:
            lines.append("%d %s" % (worst, func))
    return [FRAME_TAG + line for line in lines]


def make_budgets(text):
    """Returns a budget file made from the frame lines (FRAME_TAG) of a log (see frame_lines()), with the margin of
    margin() added to each frame (the same block more than once is taken once); raises InputError if there are no
    frame lines, the log has different blocks, or a function has no frame."""
    lines = []
    for raw in text.splitlines():
        i = raw.find(FRAME_TAG)
        if i >= 0:
            lines.append(raw[i + len(FRAME_TAG):].rstrip())
    if not lines:
        raise InputError("no \"%s\" lines found" % FRAME_TAG.strip())
    # a block starts with its @compiler line; a log with the same block more than once (a job that ran the check
    # twice) gives it once, and one with different blocks is refused
    blocks = []
    for line in lines:
        if line.startswith("@compiler ") or not blocks:
            blocks.append([])
        blocks[-1].append(line)
    distinct = []
    for b in blocks:
        if b not in distinct:
            distinct.append(b)
    if len(distinct) > 1:
        raise InputError("the log has %d different frame blocks; pass a log with one" % len(distinct))
    lines = blocks[0]
    problems = [line[2:] for line in lines if line.startswith("# ")]
    if problems:
        raise InputError("these functions have no frame that can be budgeted: %s" % "; ".join(problems))
    settings = [line for line in lines if line.startswith("@")]
    budgets = [line.split(None, 1) for line in lines if not line.startswith("@")]
    keys = dict(line[1:].split(None, 1) for line in settings)
    header = ("Frame budgets (bytes) for %s with %s %s of the functions on the per-call path of interpreted code, "
        "checked by tools/check-stack-usage.py in a build configured with -DQORE_STACK_USAGE_REPORT=ON (issue #5852); "
        "made with \"tools/check-stack-usage.py --make-budgets\" from the frames of a Release build of a single "
        "compilation unit, plus a margin of max(%d bytes, %d%% of the frame rounded up to a multiple of %d bytes) "
        "(%s).  See "
        "tools/stack-usage-budgets.txt for what a budget means and how to change one." % (keys.get("target", "?"),
        keys.get("compiler", "?"), keys.get("compiler-version", "?"), MARGIN_MIN, MARGIN_PERCENT, MARGIN_STEP,
        ", ".join("%s %d bytes" % i for i in sorted(SPECIAL_MARGINS.items()))))
    out = ["# " + line for line in textwrap.wrap(header, 116)] + [""]
    out += settings + [""]
    for size, func in budgets:
        out.append("%d %s" % (int(size) + margin(func, int(size)), func))
    text = "\n".join(out) + "\n"
    # what was made must be a budget file
    parse_budgets(text, "<made budgets>")
    return text


def print_skipped_frames(config, results, compiler, version, target):
    """Prints the frames of the budgeted functions (see frame_lines()) and how a budget file is made from them"""
    print("stack usage: the frames of the budgeted functions in this build; a budget file of this build's compiler is "
        "made from them with: tools/check-stack-usage.py --make-budgets <this log> > "
        "tools/stack-usage-budgets-%s-%s%s.txt" % (normalize_target(target), "clang" if "clang" in compiler.lower()
        else compiler.lower(), compiler_major(version)))
    for line in frame_lines(config, results):
        print(line)


def skip_exit_code(text):
    """Returns the exit status of a skipped check: 0, or 3 to 255 (1 and 2 are those of a failed check and an input
    error)"""
    try:
        code = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError("not a number: %r" % text)
    if code != 0 and not 3 <= code <= 255:
        raise argparse.ArgumentTypeError("%d is not 0 or 3 to 255 (1 and 2 are the exit status of a failed check and "
            "an input error)" % code)
    return code


def main(argv=None):
    parser = argparse.ArgumentParser(description="check libqore hot-path stack frames against budgets")
    parser.add_argument("build_dir", help="a build directory configured with -DQORE_STACK_USAGE_REPORT=ON")
    parser.add_argument("--budgets", help="the budget file (default: the tools/stack-usage-budgets*.txt file of the "
        "build's target, or %s)" % DEFAULT_BUDGETS)
    parser.add_argument("--force", action="store_true",
        help="check the budgets even if the build is not the one they are calibrated for")
    parser.add_argument("--verbose", "-v", action="store_true", help="print the signature that matched each budget")
    parser.add_argument("--allow-no-symbols", action="store_true",
        help="check the records only if the object files or objdump are missing (by default, that is an error)")
    parser.add_argument("--frames", action="store_true",
        help="also print the frames of the budgeted functions as \"%s\" lines, which --make-budgets reads (they "
        "are printed when a Release build is not one the budgets are calibrated for)" % FRAME_TAG.strip())
    parser.add_argument("--make-budgets", metavar="LOG",
        help="print a budget file made from the \"%s\" lines of LOG (- for stdin), such as a CI job's log, with "
        "the margin rule of margin(); BUILD_DIR is not given" % FRAME_TAG.strip())
    parser.add_argument("--skip-exit-code", type=skip_exit_code, default=0, metavar="CODE",
        help="the exit status when the check is skipped: 0 (the default) or 3 to 255, as 1 and 2 are those of a "
        "failed check and an input error (CI's suites run with qore_ci_suite_skippable take 77 as skipped)")
    if argv is None:
        argv = sys.argv[1:]
    if any(a == "--make-budgets" or a.startswith("--make-budgets=") for a in argv):
        mb = argparse.ArgumentParser(description="make a budget file from frame lines")
        mb.add_argument("--make-budgets", metavar="LOG", required=True)
        margs = mb.parse_args(argv)
        try:
            try:
                text = sys.stdin.read() if margs.make_budgets == "-" else Path(margs.make_budgets).read_text(
                    errors="replace")
            except OSError as e:
                raise InputError("cannot read %s: %s" % (margs.make_budgets, e))
            sys.stdout.write(make_budgets(text))
        except InputError as e:
            print("stack usage: ERROR: %s" % e, file=sys.stderr)
            return 2
        return 0
    args = parser.parse_args(argv)

    try:
        config_path = Path(args.build_dir) / CONFIG_NAME
        try:
            config = parse_config(config_path.read_text())
        except OSError:
            raise InputError("%s not found: configure the build with -DQORE_STACK_USAGE_REPORT=ON" % config_path)
        # the target is the compiler's -dumpmachine triple, which CMake runs without failing the configuration: an
        # empty one would match no budget file and skip the build as UNCALIBRATED-TARGET
        if not config.get("target"):
            raise InputError("%s has no target (the compiler's -dumpmachine triple, which CMake writes): check that "
                "the compiler runs with -dumpmachine and reconfigure the build" % config_path)
        # an empty compiler or compiler version would match no budget file and skip the build as UNCALIBRATED-COMPILER
        for key in ("compiler", "compiler-version"):
            if not config.get(key):
                raise InputError("%s has no %s (CMake's CMAKE_CXX_COMPILER_ID and CMAKE_CXX_COMPILER_VERSION): "
                    "reconfigure the build" % (config_path, key))
        budget_path = Path(args.budgets) if args.budgets else select_budgets(config.get("target", ""),
            compiler=config.get("compiler"), version=config.get("compiler-version"))
        # a target without a budget file of its own is checked against none (the default file, of another target, is
        # only reported); a budget file given with --budgets is the build's
        uncalibrated_target = not args.budgets and not target_budgets(config.get("target", ""))
        try:
            settings, budgets = parse_budgets(budget_path.read_text(), str(budget_path))
        except OSError as e:
            raise InputError("cannot read %s: %s" % (budget_path, e))
        args.budgets = str(budget_path)

        compiler = config.get("compiler", "?")
        version = config.get("compiler-version", "?")
        build_type = config.get("build-type", "?")
        target = config.get("target", "?")
        print("stack usage: %s %s, %s build for %s; budgets calibrated for %s, %s build for %s" % (compiler, version,
            build_type, target, settings["compiler"], settings["build-type"], settings["target"]))
        mismatch = calibration_mismatch(settings, config)
        print_frames = args.frames
        if mismatch:
            if build_type.lower() != "release" and not args.force:
                print("stack usage: SKIPPED: not a Release build (build type %s): frame budgets are calibrated for "
                    "Release builds only; per-level growth in debug builds is covered by recursion-frame-budget.qtest"
                    % build_type)
                return args.skip_exit_code
            # only a build of a target, or of a compiler and major version, that has no budget file yet is skipped (its
            # frames make one); one that has, but differs in its flags, hardening, link-time optimization, target or
            # compilation units, is MISCALIBRATED and fails: a change of the build must not turn the check off
            miscalibrated = not uncalibrated_target and compiler_mismatch(settings, config) is None
            if args.force:
                print("stack usage: note: the budgets are not calibrated for this build: %s" % mismatch)
            elif uncalibrated_target:
                print("stack usage: SKIPPED: UNCALIBRATED-TARGET: no budget file for the build's target %s (the "
                    "default budgets, %s, are for %s; use --force to check them anyway)" % (target, budget_path,
                    settings["target"]))
            elif miscalibrated:
                print("stack usage: FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are "
                    "not calibrated for this build: %s (%s): restore the build's settings, or if the change is "
                    "intended, make its budget file from the frames below (--make-budgets)" % (mismatch, budget_path))
            else:
                print("stack usage: SKIPPED: UNCALIBRATED-COMPILER: no budgets for this build's compiler and major "
                    "version: %s (%s; use --force to check them anyway)" % (mismatch, budget_path))
            # a failure or skip returns below, with the frames of this build
            exit_code = 1 if miscalibrated else args.skip_exit_code

        if mismatch and not args.force:
            # the frames of a build that is skipped are printed when they can be computed; when they cannot (no .su
            # files, object files or objdump), the build is skipped all the same, as before
            try:
                frames = collect_frames(args.build_dir)
                if not frames:
                    raise InputError("no .su files found under %s" % args.build_dir)
                missing = missing_symbols(budgets, frames)
                if missing and not args.allow_no_symbols:
                    raise InputError("the symbol tables of the object files of %s cannot be read (no object file, or "
                        "no objdump)" % ", ".join(missing))
                results = check(budgets, frames)
            except InputError as e:
                print("stack usage: note: the frames of this build are not printed: %s" % e)
                return exit_code
            print_skipped_frames(config, results, compiler, version, target)
            return exit_code

        frames = collect_frames(args.build_dir)
        if not frames:
            raise InputError("no .su files found under %s: was libqore built with -DQORE_STACK_USAGE_REPORT=ON?" %
                args.build_dir)
        missing = missing_symbols(budgets, frames)
        if missing:
            msg = ("the symbol tables of the object files of %s cannot be read (no object file, or no objdump): the "
                "functions that partial inlining split cannot be found" % ", ".join(missing))
            if not args.allow_no_symbols:
                raise InputError(msg + " (use --allow-no-symbols to check the records only)")
            print("stack usage: note: " + msg)
        results = check(budgets, frames)
    except InputError as e:
        print("stack usage: ERROR: %s" % e, file=sys.stderr)
        return 2

    if print_frames:
        print_skipped_frames(config, results, compiler, version, target)

    failed = 0
    for func, budget, worst, signature, split, problem in results:
        if problem:
            print("%-8s %-55s budget %5d B: %s" % (problem[0], func, budget, problem[1]))
            failed += 1
            continue
        if split:
            print("SPLIT    %-55s budget %5d B: %s was split by partial inlining (%s); its frame can't be checked "
                "from .su: review it and add a budget for head+part, or prevent the split (e.g. "
                "__attribute__((noinline)) on the cold part or restructuring)" % (func, budget, func, split))
            failed += 1
            continue
        if worst is None:
            print("MISSING  %-55s budget %5d B: no frame found (renamed, or inlined into its callers)" % (func, budget))
            failed += 1
            continue
        status = "OK" if worst <= budget else "OVER"
        if worst > budget:
            failed += 1
        print("%-8s %-55s %5d B  budget %5d B  (%+d)" % (status, func, worst, budget, worst - budget))
        if args.verbose:
            print("         %s" % signature)
    if failed:
        print("stack usage: FAILED: %d function(s) over budget, missing, split, folded, dynamic, without symbol or "
            "code, or calling an overload; a frame on the per-call path of interpreted code costs its size at every "
            "level of a recursion: shrink it, or if the growth is justified, raise the budget in %s and explain why in "
            "the commit"
            % (failed, args.budgets))
        return 1
    print("stack usage: OK: %d function(s) within budget" % len(budgets))
    return 0


if __name__ == "__main__":
    sys.exit(main())
