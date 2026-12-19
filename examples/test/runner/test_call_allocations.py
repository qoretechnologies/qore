#!/usr/bin/env python3
"""A call of a user function allocates nothing once warmed up (qore#5728)

The IR interpreter and the native code that calls through it made heap allocations in every call: a hash map that
counted the slots of the arguments (one allocation per argument and one for its buckets), and the array of the
NaN-boxed arguments of a call of more than 8 arguments; so the cost of a call depended on the state of the allocator.
They now take their arrays from storage of the thread that is kept between calls (IRCallScratch).

These tests count the calls of the allocation functions (malloc() and the like, operator new) under callgrind in a
loop of calls of a function of 1, 8, 12, 16, 17 and 32 int parameters (all given one local, or each a value of its
own). Each cell runs in its own Program. Cells with the same mode and loop location share a Callgrind process.
After warming up, the cell runs the same loop twice with different lengths. Callgrind dumps and resets its counters
at each getppid() marker. The difference of the two measured counts divided by the difference in iterations is the
number of allocations per call, which must be 0 in the ir, tiered (QORE_IR_THRESHOLD=1 QORE_JIT_THRESHOLD=1) and
jit modes, with the loop in a function and, in jit mode, also at the top level (which jit mode compiles to native
code).  QORE_JIT_SYNC_COMPILE=1 makes a compilation that a call starts end before the call goes on, so that the
background compilation of the tiered mode finishes before the two measured intervals.
The counts are counts of calls, which do not depend on the load of the host or on the layout of the heap.  A function
that allocates in every call (it builds a string) shows that the count sees the allocations.

A call of a function of two variants whose arguments have no type when it is parsed (an object, an int or a string
read from a list<auto>) is matched at run time: the IR interpreter's generic call code and the
native code's call helper built a new argument list for it, the generic call code also a copy of the call's node, and
the helper an exception sink, in every call (3 calls of operator new and 5 of malloc).  They take the list from the
thread's spare lists now (the spare implicit argument lists for up to 15 arguments, a larger one kept with storage for up
to 256 values, which a call of up to 205 arguments grows it to), which get it back when the called code kept no
reference to it (qore#8056), and such a call allocates nothing either.

A call of a function of more than about 120 parameters fills more than one block of the thread's local variable stack
(64 entries), on which the IR interpreter binds the parameters of a direct call and the generic call code those of a
call matched at run time: the stack kept only one block after the current one, so that the call freed the others when
it returned and allocated them again in the next call (2 calls of operator new and 2 of malloc for 205 parameters).
The stack keeps the blocks that it has used now, up to a bound (qore#8106): direct calls of 130, 205 and 300 arguments
allocate nothing, and calls of that many arguments matched at run time allocate only what a call of 16 arguments does,
whose argument list grows beyond what a spare list holds.

The qore tested is QORE_BINARY, else the one in QORE_TEST_BUILD_DIR, else build/qore in this tree, with the libqore of
its directory; the tests are skipped without one or without valgrind.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from concurrent.futures import ThreadPoolExecutor
import collections
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest


# Only the CI matrix has a dedicated job for this module. Local discovery runs every cell.
if os.environ.get("QORE_CI_CMAKE_SUITE") == "runner":
    raise unittest.SkipTest("the companion call-allocations CI job runs this module")


ROOT = Path(__file__).resolve().parents[3]

#: the numbers of parameters of the functions called: up to 8 arguments are on the C++ stack and up to 16 are counted by
#: a scan; more are in the thread's scratch storage
ARG_COUNTS = (1, 8, 12, 16, 17, 32)

#: the lengths of the measured intervals; a separate N0 iterations warm up scratch storage, frames and promotion
N0 = 200
N1 = 1200

#: the allocation functions whose calls are counted (operator new and its variants are counted by their prefix)
ALLOC_FUNCTIONS = {"malloc", "calloc", "realloc", "reallocarray", "aligned_alloc", "posix_memalign", "memalign",
                   "valloc", "pvalloc", "__libc_malloc", "__libc_calloc", "__libc_realloc", "__libc_memalign",
                   "__libc_valloc", "__libc_pvalloc"}


# At -O0 Callgrind can see the standard placement forms as calls. They return the supplied storage.
# Match the entire demangled name so that allocating overloads with extra arguments still count.
PLACEMENT_NEW = {f"{op}({size}, void*)" for op in ("operator new", "operator new[]")
                 for size in ("unsigned long", "unsigned int", "unsigned long long")}


def qore_binary():
    """Returns the qore to test, or None"""
    binary = os.environ.get("QORE_BINARY")
    if binary:
        return Path(binary)
    build = os.environ.get("QORE_TEST_BUILD_DIR")
    candidate = Path(build) / "qore" if build else ROOT / "build/qore"
    return candidate if candidate.exists() else None


#: the kinds of the arguments of the calls matched at run time (qore#8056)
RUNTIME_MATCHED_KINDS = ("object", "int", "string")


#: the numbers of arguments of the calls matched at run time: a small spare list holds up to 15 (LIST_PAD) without
#: growing, and the larger spare list of a thread is kept with storage for up to 256 values, which a call of up to 205
#: arguments grows it to (QORE_THREAD_CALL_ARGS_LARGE_MAX in qore_thread_intern.h)
RUNTIME_MATCHED_NARGS = (1, 2, 15, 16, 32)

#: a call of many arguments, which reuses the larger spare list; checked in ir mode only, as the JIT compiles a function
#: of so many parameters slowly under callgrind, and its call helper takes the same lists.  A call of up to 205
#: arguments reuses its list, but a function of more than about 120 parameters allocates blocks of the thread's local
#: variable stack in every call (qore#8106), so this one has fewer
RUNTIME_MATCHED_MANY_NARGS = 100

#: a call of more arguments grows its list beyond that, so it is freed when the call returns
RUNTIME_MATCHED_GROWING_NARGS = 206


def _intern_define(header, name):
    """Returns the integer value of a #define in an internal header of the library"""
    text = (ROOT / "include" / "qore" / "intern" / header).read_text()
    m = re.search(r"^#define\s+" + name + r"\s+(\d+)\b", text, re.M)
    assert m, f"#define {name} not found in {header}"
    return int(m.group(1))


def _largest_kept_spare_nargs():
    """Returns the largest number of arguments of a call whose argument list the thread keeps as its larger spare list
    (qore#8056): a call of n arguments grows a new list to n + max(n / 4, LIST_PAD) entries, and the list is kept when
    that is at most QORE_THREAD_CALL_ARGS_LARGE_MAX"""
    list_pad = _intern_define("qore_list_private.h", "LIST_PAD")
    large_max = _intern_define("qore_thread_intern.h", "QORE_THREAD_CALL_ARGS_LARGE_MAX")
    n = list_pad + 1
    while (n + 1) + max((n + 1) // 4, list_pad) <= large_max:
        n += 1
    return n


#: the largest number of run-time-matched arguments whose list is reused (205 with the current constants)
RUNTIME_MATCHED_KEPT_NARGS = _largest_kept_spare_nargs()


#: the numbers of arguments of the calls whose parameters fill more than one block of the thread's local variable stack
#: (64 entries), which keeps its blocks between calls (qore#8106)
MANY_LOCALS_NARGS = (130, 205, 300)


def measured_loop(args, n0, n1):
    """Enter run() twice before measuring to warm tiered call sites as well as the loop body."""
    return """int sub run(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f(%(args)s);
    }
    return t;
}
foreach int n in (1, %(n0)d, %(n0)d, %(n1)d) {
    if (ENV.L == "fn") {
        run(n);
    } else {
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += f(%(args)s);
        }
    }
    # The return value is used so the optimizer keeps the call that ends this interval.
    if (!getppid()) { throw "TEST-ERROR", "missing parent"; }
}
""" % {"args": args, "n0": n0, "n1": n1}


def runtime_matched_script(kind, nargs, n0, n1):
    """Returns a script that calls a function of nargs parameters with arguments read from a list<auto>,
    whose values have no type when the call is parsed, of a function with two variants that differ in the type of
    the first parameter, so that the variant of the call is matched at run time (qore#8056): objects, ints or
    strings, in a function (L=fn) or at the top level (L=top)

    A function of a single variant is not enough: its call is compiled as a direct call, which checks the types of
    the arguments at run time and makes no argument list, so its cells would measure no call matched at run time"""
    decl, param, body, other = {
        "object": ("class T { public { int v = 1; } }\nlist<auto> l = (new T(), new T(), new T(), new T());",
                   "T o", "return o.v;", "string"),
        "int": ("list<auto> l = (1, 2, 3, 4);", "int x", "return x;", "string"),
        "string": ('list<auto> l = ("a" + 1, "b" + 2, "c" + 3, "d" + 4);', "string s", "return s.size();", "bool"),
    }[kind]
    # the first parameter is the one that the body reads; the others take the same kind of value
    ptype, pname = param.split()
    rest = "".join(", %s %s%d" % (ptype, pname, k) for k in range(1, nargs))
    params = param + rest
    # the other variant, which the calls do not match: its first parameter takes another type
    other_params = "%s %s%s" % (other, pname, rest)
    if kind == "object" and nargs > RUNTIME_MATCHED_MANY_NARGS:
        # Only the first argument selects the variant. Compiling hundreds of distinct index expressions
        # twice per Program under Callgrind can exhaust the subprocess timeout (#9308). Pass one object
        # to the remaining parameters, still binding every slot and growing the same argument list.
        decl += "\nT spare();"
        args = "l[i % 4]" + ", spare" * (nargs - 1)
    else:
        args = ", ".join("l[(i + %d) %% 4]" % k if k else "l[i % 4]" for k in range(nargs))
    return """%%modern
%(decl)s
int sub f(%(params)s) { %(body)s }
int sub f(%(other_params)s) { return -1; }
""" % {"decl": decl, "params": params, "other_params": other_params, "body": body} + measured_loop(args, n0, n1)


def call_script(nargs, allocating=False, distinct=False):
    """Returns a script that calls a function of nargs int parameters, in a function (L=fn) or at the top
    level (L=top); with distinct, each argument is a value of its own (i + k), otherwise all are the local i"""
    params = ", ".join("int a%d" % i for i in range(nargs))
    args = ", ".join(("i + %d" % k if k else "i") if distinct else "i" for k in range(nargs))
    body = "return a0 + a%d;" % (nargs - 1)
    if allocating:
        # a string built in every call, which allocates
        body = "string s = sprintf(\"%%d-%%d\", a0, a%d); return s.size();" % (nargs - 1)
    return """%%modern
int sub f(%(params)s) { %(body)s }
""" % {"params": params, "body": body} + measured_loop(args, N0, N1)


def parse_alloc_calls(path):
    """Returns the number of calls of the allocation functions in a callgrind output file, by kind (\"operator new\"
    for operator new and its variants, \"malloc\" for the C allocation functions)"""
    names = {}

    def name(text):
        # name compression: "(<id>) <name>" the first time, "(<id>)" afterwards
        m = re.match(r"\((\d+)\)(?: (.*))?$", text)
        if not m:
            return text
        if m.group(2) is not None:
            names[m.group(1)] = m.group(2)
        return names.get(m.group(1), text)

    counts = collections.Counter()
    callee = None
    with open(path, errors="replace") as f:
        for line in f:
            if line.startswith("cfn="):
                callee = name(line[4:].rstrip("\n"))
            elif line.startswith("fn="):
                # a function's name is compressed in fn= lines too
                name(line[3:].rstrip("\n"))
            elif line.startswith("calls=") and callee is not None:
                n = int(line[6:].split()[0])
                if callee.startswith("operator new") and callee not in PLACEMENT_NEW:
                    counts["operator new"] += n
                elif callee in ALLOC_FUNCTIONS:
                    counts["malloc"] += n
    return counts


class CallAllocationTest(unittest.TestCase):
    """The calls of the allocation functions per call of a user function"""

    @classmethod
    def setUpClass(cls):
        cls.qore = qore_binary()
        cls.valgrind = shutil.which("valgrind")

    def setUp(self):
        if not self.valgrind:
            self.skipTest("valgrind is not installed")
        if not self.qore:
            self.skipTest("no qore: set QORE_BINARY or QORE_TEST_BUILD_DIR, or build build/qore")
        self.tmp = Path(tempfile.mkdtemp(prefix="qore-call-alloc-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def count_group(self, mode, location, cases):
        """Profile independent Programs in one Qore process to pay Valgrind startup once per group."""
        output = self.tmp / ("cg-%s-%s" % (mode, location))
        scripts = []
        for i, (_, source, _) in enumerate(cases):
            script = self.tmp / ("%s-%d.q" % (output.name, i))
            script.write_text(source)
            scripts.append(str(script))

        driver = output.with_suffix(".q")
        driver.write_text("""%%modern
foreach string script in (ARGV) {
    Program p();
    p.setExecMode(EM_%s);
    p.parse(File::readTextFile(script), script);
    p.run();
}
""" % mode.upper())
        env = {k: v for k, v in os.environ.items() if k not in ("QORE_MODULE_DIR", "QORE_INCLUDE_DIR")}
        env.update(L=location, QORE_JIT_SYNC_COMPILE="1")
        if sys.platform.startswith("linux"):
            env["LD_LIBRARY_PATH"] = str(self.qore.resolve().parent)
        if mode == "tiered":
            env.update(QORE_IR_THRESHOLD="1", QORE_JIT_THRESHOLD="1")
        else:
            env.pop("QORE_IR_THRESHOLD", None)
            env.pop("QORE_JIT_THRESHOLD", None)

        args = [self.valgrind, "--tool=callgrind", "--dump-after=getppid", "--callgrind-out-file=%s" % output,
                str(self.qore), "-b", "--exec-mode=ir", str(driver), *scripts]
        p = subprocess.run(args, env=env, capture_output=True, text=True, timeout=600)
        if p.returncode:
            raise RuntimeError("%s exited with %d: %s" % (" ".join(args), p.returncode, p.stderr[-2000:]))
        self.assertEqual(len(cases) * 4, len(list(self.tmp.glob(output.name + ".[0-9]*"))))
        result = {}
        for i, (cell, _, iterations) in enumerate(cases):
            # Each dump resets the counters. Discard both warmup intervals, including compilation and first-use allocations.
            c0 = parse_alloc_calls("%s.%d" % (output, i * 4 + 3))
            c1 = parse_alloc_calls("%s.%d" % (output, i * 4 + 4))
            result[cell] = {kind: (c1[kind] - c0[kind]) / iterations for kind in ("operator new", "malloc")}
        return result

    def count_groups(self, groups):
        cpus = len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else (os.cpu_count() or 2)
        with ThreadPoolExecutor(max_workers=max(1, min(4, cpus // 2))) as pool:
            jobs = [pool.submit(self.count_group, *group, cases) for group, cases in groups.items()]
            return {cell: counts for job in jobs for cell, counts in job.result().items()}

    def run_cells(self, cells, allocating=False, distinct=False):
        groups = collections.defaultdict(list)
        for cell in cells:
            nargs, mode, location = cell
            groups[mode, location].append((cell, call_script(nargs, allocating, distinct), N1 - N0))
        return self.count_groups(groups)

    def test_calls_allocate_nothing(self):
        cells = [(nargs, mode, "fn") for mode in ("ir", "tiered", "jit") for nargs in ARG_COUNTS]
        cells += [(nargs, "jit", "top") for nargs in ARG_COUNTS]
        for (nargs, mode, location), counts in self.run_cells(cells).items():
            with self.subTest(nargs=nargs, mode=mode, location=location):
                self.assertEqual({"operator new": 0, "malloc": 0}, counts)

    def test_calls_of_distinct_arguments_allocate_nothing(self):
        # each argument in a slot of its own: the counts of a call of more than 16 have an entry for each
        cells = [(nargs, mode, "fn") for mode in ("ir", "tiered") for nargs in (12, 17, 32)]
        for (nargs, mode, location), counts in self.run_cells(cells, distinct=True).items():
            with self.subTest(nargs=nargs, mode=mode, location=location):
                self.assertEqual({"operator new": 0, "malloc": 0}, counts)

    def run_runtime_matched_cells(self, cells):
        """Returns the allocations per call of the cells (kind, mode, location, nargs), run side by side"""
        groups = collections.defaultdict(list)
        for cell in cells:
            kind, mode, location, nargs = cell
            n0, n1 = (N0, N1) if nargs <= 32 else (N0 // 10, N1 // 10)
            groups[mode, location].append((cell, runtime_matched_script(kind, nargs, n0, n1), n1 - n0))
        return self.count_groups(groups)

    def test_runtime_matched_calls_allocate_nothing(self):
        # calls whose variant is matched at run time take their argument list from the thread's spare lists (qore#8056)
        cells = [(kind, mode, location, 1) for mode in ("ir", "tiered", "jit") for location in ("fn", "top")
                 for kind in RUNTIME_MATCHED_KINDS]
        # the numbers of arguments that a spare list holds without growing, also at the top level
        cells += [("object", mode, location, nargs) for mode in ("ir", "tiered", "jit") for location in ("fn", "top")
                  for nargs in RUNTIME_MATCHED_NARGS if nargs != 1]
        cells.append(("object", "ir", "fn", RUNTIME_MATCHED_MANY_NARGS))
        for (kind, mode, location, nargs), counts in self.run_runtime_matched_cells(cells).items():
            with self.subTest(kind=kind, mode=mode, location=location, nargs=nargs):
                self.assertEqual({"operator new": 0, "malloc": 0}, counts)

    def test_calls_of_many_parameters_allocate_nothing(self):
        # the parameters of a call of more than 120 fill more than one block of the thread's local variable stack,
        # whose blocks are kept between calls (qore#8106): the IR interpreter binds them there (ir, tiered and the jit
        # mode's top level); a function that jit mode compiles to native code keeps them in native storage, and its
        # cells check that it allocates nothing either
        cells = [(nargs, mode, "fn") for mode in ("ir", "tiered", "jit") for nargs in MANY_LOCALS_NARGS]
        cells += [(nargs, "jit", "top") for nargs in MANY_LOCALS_NARGS]
        for (nargs, mode, location), counts in self.run_cells(cells).items():
            with self.subTest(nargs=nargs, mode=mode, location=location):
                self.assertEqual({"operator new": 0, "malloc": 0}, counts)

    def test_runtime_matched_calls_of_many_parameters_allocate_only_their_list(self):
        # a call matched at run time binds its parameters on the thread's local variable stack too, which keeps its
        # blocks between calls (qore#8106), so a call of more than 120 arguments allocates at most its argument list:
        # - nothing for up to RUNTIME_MATCHED_KEPT_NARGS arguments, whose list the thread keeps as its larger spare
        #   list (qore#8056)
        # - what a call of RUNTIME_MATCHED_GROWING_NARGS arguments allocates for more, whose list grows beyond that and
        #   is freed (see test_runtime_matched_calls_of_many_arguments_allocate()); the list grows once, to its full
        #   size, so that its allocations do not depend on the number of arguments
        self.assertEqual(RUNTIME_MATCHED_KEPT_NARGS + 1, RUNTIME_MATCHED_GROWING_NARGS)
        cells = [("object", mode, "fn", nargs) for mode in ("ir", "tiered", "jit")
                 for nargs in (RUNTIME_MATCHED_GROWING_NARGS,) + MANY_LOCALS_NARGS]
        results = self.run_runtime_matched_cells(cells)
        for (kind, mode, location, nargs), counts in results.items():
            if nargs == RUNTIME_MATCHED_GROWING_NARGS:
                continue
            with self.subTest(mode=mode, nargs=nargs):
                if nargs <= RUNTIME_MATCHED_KEPT_NARGS:
                    self.assertEqual({"malloc": 0, "operator new": 0}, dict(counts))
                else:
                    self.assertEqual(results[(kind, mode, location, RUNTIME_MATCHED_GROWING_NARGS)], counts)

    def test_runtime_matched_calls_of_many_arguments_allocate(self):
        # negative test: a call of more arguments than the larger spare list is kept for grows its list beyond that,
        # and the list is freed when the call returns, so it allocates in every call
        cells = [("object", "ir", "fn", RUNTIME_MATCHED_GROWING_NARGS)]
        for (kind, mode, location, nargs), counts in self.run_runtime_matched_cells(cells).items():
            with self.subTest(mode=mode, nargs=nargs):
                self.assertGreaterEqual(counts["malloc"], 1)

    def test_allocations_are_counted(self):
        # negative test: a call that allocates is seen, in each mode
        cells = [(nargs, mode, "fn") for mode in ("ir", "tiered", "jit") for nargs in (1, 17)]
        for (nargs, mode, location), counts in self.run_cells(cells, True).items():
            with self.subTest(nargs=nargs, mode=mode, location=location):
                self.assertGreaterEqual(counts["malloc"], 1)


class ParseAllocCallsTest(unittest.TestCase):
    """The count of the allocation calls in a callgrind output file"""

    def test_many_parameters_use_one_dynamic_argument_read(self):
        # Bound the work compiled under Callgrind without changing the arity or resolving the overload at parse time.
        for nargs in MANY_LOCALS_NARGS + (RUNTIME_MATCHED_GROWING_NARGS,):
            script = runtime_matched_script("object", nargs, 20, 120)
            calls = re.findall(r"t \+= f\((.*)\);", script)
            self.assertEqual(len(calls), 2)
            for args in calls:
                self.assertEqual(len(args.split(", ")), nargs)
                self.assertEqual(args.count("l["), 1)
                self.assertTrue(args.startswith("l[i % 4], "))

    def test_parse_alloc_calls(self):
        # the name compression of callgrind's output: a name is given once with its id, then by its id alone
        out = Path(tempfile.mkdtemp(prefix="qore-call-alloc-parse-")) / "cg.out"
        self.addCleanup(shutil.rmtree, out.parent, True)
        out.write_text("fn=(1) main\n"
                       "cfn=(2) malloc\ncalls=3 0\n0 10\n"
                       "cfn=(3) operator new(unsigned long)\ncalls=2 0\n0 10\n"
                       "fn=(4) other\n"
                       "cfn=(2)\ncalls=4 0\n0 10\n"
                       "cfn=(5) free\ncalls=7 0\n0 10\n"
                       "cfn=(3)\ncalls=1 0\n0 10\n")
        self.assertEqual({"malloc": 7, "operator new": 3}, dict(parse_alloc_calls(out)))

    def test_nonallocating_placement_new(self):
        # A name can first occur as a caller or as a callee. Both share the same compression table.
        with tempfile.TemporaryDirectory(prefix="qore-call-alloc-parse-") as directory:
            out = Path(directory) / "cg.out"
            for size in ("unsigned long", "unsigned int", "unsigned long long"):
                with self.subTest(size=size):
                    out.write_text(f"fn=(1) operator new({size}, void*)\n"
                                   "fn=(2) main\ncfn=(1)\ncalls=11 0\n0 10\n"
                                   f"cfn=(3) operator new[]({size}, void*)\ncalls=7 0\n0 10\n"
                                   "cfn=(3)\ncalls=5 0\n0 10\n")
                    self.assertEqual({}, dict(parse_alloc_calls(out)))

    def test_allocating_new_overloads(self):
        with tempfile.TemporaryDirectory(prefix="qore-call-alloc-parse-") as directory:
            out = Path(directory) / "cg.out"
            for op in ("operator new", "operator new[]"):
                for args in ("unsigned long", "unsigned long, std::align_val_t",
                             "unsigned long, std::nothrow_t const&",
                             "unsigned long, std::align_val_t, std::nothrow_t const&",
                             "unsigned long, void*, Arena&", "unsigned long, void const*"):
                    with self.subTest(op=op, args=args):
                        out.write_text(f"fn=(2) {op}({args})\nfn=(1) main\ncfn=(2)\ncalls=2 0\n0 10\n"
                                       "cfn=(2)\ncalls=3 0\n0 10\n")
                        self.assertEqual({"operator new": 5}, dict(parse_alloc_calls(out)))


if __name__ == "__main__":
    unittest.main()
