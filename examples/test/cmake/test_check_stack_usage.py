#!/usr/bin/env python3
"""Tests of the stack usage check (tools/check-stack-usage.py, tools/stack-usage-budgets.txt; issue #5852).

- the budget file of the repository parses, names each function once and is calibrated for a compiler and build
  type;
- .su records of GCC and Clang are parsed, and a budget matches a function's own frame only: not a lambda or local
  class inside it, not a function of another class whose name ends with the same name, and every clone of it;
- the frame of a function is its largest record; a function with a .part clone (partial inlining) in the symbol
  table fails as SPLIT, not its .cold fragments (with g++ and objdump: the samples of GCC's clones in
  stack-usage-samples);
- a frame over its budget and a function with no frame fail the check, frames within budget pass it, a build made
  with another compiler or major version, build type, flags or target (C library) is skipped unless --force is
  given, and a build directory without the configuration that QORE_STACK_USAGE_REPORT writes, or without .su files,
  is an input error.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import contextlib
import importlib.util
import io
from pathlib import Path
import os
import platform
import re
import shutil
import subprocess
import tempfile
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools" / "check-stack-usage.py"
BUDGETS = ROOT / "tools" / "stack-usage-budgets.txt"


def load_tool():
    spec = importlib.util.spec_from_file_location("check_stack_usage", str(TOOL))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


csu = load_tool()

GCC_SU = (
    "/src/lib/Function.cpp:10:10:QoreValue UserVariantBase::eval(const char*, CodeEvaluationHelper*, QoreObject*, "
    "ExceptionSink*, const qore_class_private*, bool) const\t512\tstatic\n"
    "/src/lib/QoreClass.cpp:20:11:QoreValue NormalMethodFunction::evalMethodTmpArgs(ExceptionSink*, RuntimeConfig&, "
    "const AbstractQoreFunctionVariant*, QoreObject*, QoreListNode*, const qore_class_private*, "
    "const QoreTypeParamInstantiation*, const AbstractQoreFunctionVariant**) const\t896\tstatic\n"
    # a lambda inside the function is not the function
    "/src/lib/QoreClass.cpp:30:5:NormalMethodFunction::evalMethodTmpArgs(ExceptionSink*, RuntimeConfig&) const::"
    "<lambda()>\t4000\tstatic\n"
    # nor is a function of a class whose name ends with the same name
    "/src/lib/QoreClass.cpp:40:5:QoreValue XNormalMethodFunction::evalMethodTmpArgs(int)\t5000\tstatic\n"
    # nor one of a nested class with the same name
    "/src/lib/QoreClass.cpp:45:5:QoreValue Outer::NormalMethodFunction::evalMethodTmpArgs(int)\t5000\tstatic\n"
    # an overload of the function: the largest of them counts
    "/src/lib/Function.cpp:60:10:QoreValue UserVariantBase::eval(const char*, ExceptionSink*) const\t600\t"
    "dynamic,bounded\n"
    "this line is not a frame record\n"
)

CLANG_SU = "/src/lib/Function.cpp:10:10:UserVariantBase::eval\t512\tstatic\n"


@contextlib.contextmanager
def build_dir(su_text, compiler="GNU", build_type="Release", write_config=True, target="x86_64-linux-gnu",
        version="15.2.0", build_type_flags="-O3 -DNDEBUG", cxx_flags="-fno-strict-aliasing -std=c++20",
        hardening="_FORTIFY_SOURCE=3 __CET__=3 __SSP_STRONG__=3", ipo="0", single_unit=None):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        if write_config:
            (tmp / "stack-usage-config.txt").write_text(
                "# test\ncompiler=%s\ncompiler-version=%s\nbuild-type=%s\nbuild-type-flags=%s\ncxx-flags=%s\n"
                "hardening=%s\nipo=%s\ntarget=%s\n"
                % (compiler, version, build_type, build_type_flags, cxx_flags, hardening, ipo, target))
            if single_unit is not None:
                with (tmp / "stack-usage-config.txt").open("a") as f:
                    f.write("single-compilation-unit=%s\n" % single_unit)
        if su_text is not None:
            obj = tmp / "CMakeFiles" / "libqore.dir" / "lib"
            obj.mkdir(parents=True)
            (obj / "single-compilation-unit.cpp.su").write_text(su_text)
        yield tmp


def frames_of(su_text, path=None):
    """Returns the frame records of .su text as collect_frames() returns them."""
    frames = []
    for line in su_text.splitlines():
        rec = csu.parse_su_line(line)
        if rec:
            frames.append((rec[0], rec[1], path, rec[2], csu.su_line_dynamic(line)))
    return frames


def run(argv, allow_no_symbols=True):
    """Runs the check; the fixtures have .su files without object files, so their symbol tables are not required
    unless allow_no_symbols is False"""
    out = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = csu.main((["--allow-no-symbols"] if allow_no_symbols else []) + argv)
    return rc, out.getvalue(), err.getvalue()


def write_budgets(tmp, body,
        settings="@compiler GNU\n@build-type Release\n@compiler-version 15.2.0\n@target x86_64-linux-gnu\n"):
    path = Path(tmp) / "budgets.txt"
    path.write_text(settings + body)
    return str(path)


# the frames that check-stack-usage.py --force reported for the release builds in CI's arm64 images (GCC 15.2):
# Ubuntu (aarch64-linux-gnu) and Alpine (aarch64-alpine-linux-musl)
ARM64_RELEASE_FRAMES = {
    "aarch64-linux-gnu": {
        "QoreIRInterpreter::execute": 3488, "tryExecuteInterpreterInlineIRFunction": 768,
        "tryExecuteInterpreterInlineIRStaticMethod": 784, "evalAndRef": 48, "AbstractQoreNode::eval": 64,
        "AbstractMethodCallNode::exec": 160, "NormalMethodFunction::evalMethodTmpArgs": 768,
        "StaticMethodFunction::evalMethodTmpArgs": 768, "qore_method_private::evalNormalVariant": 816,
        "UserMethodVariant::evalMethod": 64, "UserVariantBase::eval": 416, "UserClosureVariant::evalClosure": 464,
        "UserVariantBase::evalTiered": 272, "UserVariantBase::evalIntern": 128, "QoreFunction::evalFunction": 992,
        "QoreFunction::evalFunctionTmpArgs": 1008, "UserFunctionVariant::evalFunction": 0,
        "FunctionCallNode::evalImpl": 128, "StaticMethodCallNode::evalImpl": 160, "StatementBlock::execIntern": 288,
        "StatementBlock::execImpl": 224, "AbstractStatement::exec": 304, "ReturnStatement::execImpl": 112,
    },
}
ARM64_RELEASE_FRAMES["aarch64-alpine-linux-musl"] = dict(ARM64_RELEASE_FRAMES["aarch64-linux-gnu"],
    **{"QoreIRInterpreter::execute": 3504})
# the functions budgeted after that measurement, not yet measured in the arm64 images: the frame measured on x86_64
# (replace it with the arm64 frame when the arm64 budgets are measured again)
ARM64_UNMEASURED_FRAMES = {
    # qore#8207's out-of-line dispatch of a call with pre-evaluated arguments (its Lexical instance on x86_64)
    "AbstractMethodCallNode::execByNameTmpArgsDispatchEntry": 224,
}
for _frames in ARM64_RELEASE_FRAMES.values():
    _frames.update(ARM64_UNMEASURED_FRAMES)
ARM64_HARDENING = {
    "aarch64-linux-gnu": "_FORTIFY_SOURCE=3 __SSP_STRONG__=3",
    "aarch64-alpine-linux-musl": "_FORTIFY_SOURCE=2 __SSP_STRONG__=3",
}


def gnu_toolchain():
    """Returns (True, "") if g++ is GCC and objdump and c++filt are GNU binutils, which the tests of object code need
    (GCC's records and clones, GNU objdump's output), else (False, the reason); on macOS, g++ is Apple clang and
    objdump is llvm-objdump"""
    for tool in ("g++", "objdump", "c++filt"):
        if not shutil.which(tool):
            return False, "%s is not available" % tool
    try:
        macros = subprocess.run(["g++", "-dM", "-E", "-x", "c++", os.devnull], stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, universal_newlines=True).stdout
        if "__GNUC__" not in macros or "__clang__" in macros:
            return False, "g++ is not GCC"
        for tool in ("objdump", "c++filt"):
            version = subprocess.run([tool, "--version"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                universal_newlines=True).stdout
            if not version or "GNU" not in version.splitlines()[0]:
                return False, "%s is not GNU binutils" % tool
    except OSError as e:
        return False, "cannot run the toolchain: %s" % e
    return True, ""


GNU_TOOLCHAIN = gnu_toolchain()


class RepositoryBudgetsTest(unittest.TestCase):
    def test_budget_files(self):
        # every budget file parses, names the same functions, is for its own target, and is chosen for it
        files = sorted((ROOT / "tools").glob("stack-usage-budgets*.txt"))
        targets = {}
        names = None
        for path in files:
            settings, budgets = csu.parse_budgets(path.read_text(), str(path))
            self.assertNotIn(settings["target"], targets, path)
            targets[settings["target"]] = path
            if names is None:
                names = [b[0] for b in budgets]
            self.assertEqual(names, [b[0] for b in budgets], path)
            self.assertEqual(path, csu.select_budgets(settings["target"]))
        self.assertEqual(sorted(["x86_64-linux-gnu", "aarch64-linux-gnu", "aarch64-alpine-linux-musl"]),
            sorted(targets))
        self.assertEqual(csu.DEFAULT_BUDGETS, csu.select_budgets("powerpc64le-linux-gnu"))

    def test_arm64_calibration(self):
        # the release frames measured in CI's arm64 images pass their target's budgets (chosen by the target of the
        # build), by the margin of the budgets, and the x86_64 budgets do not fit them (StatementBlock::execImpl); the
        # frames of ARM64_UNMEASURED_FRAMES are x86_64 frames that only keep their functions from being MISSING here
        for target, frames in ARM64_RELEASE_FRAMES.items():
            su = "".join("/src/lib/x.cpp:%d:1:int %s(int)\t%d\tstatic\n" % (i, f, size)
                for i, (f, size) in enumerate(sorted(frames.items()), 1))
            with build_dir(su, target=target, hardening=ARM64_HARDENING[target]) as d:
                rc, out, _ = run([str(d)])
                self.assertEqual(0, rc, out)
                self.assertIn("for %s; budgets calibrated for GNU, Release build for %s" % (target, target), out)
                self.assertIn("OK: 24 function(s) within budget", out)
                rc, out, _ = run(["--budgets", str(csu.DEFAULT_BUDGETS), "--force", str(d)])
                self.assertEqual(1, rc, out)
                self.assertRegex(out, r"OVER\s+StatementBlock::execImpl")
            settings, budgets = csu.parse_budgets(csu.select_budgets(target).read_text())
            for func, budget, _ in budgets:
                # a margin of at least 32 bytes, but one array of 528 bytes more in a frame fails
                self.assertGreaterEqual(budget - frames[func], 32, func)
                self.assertLess(budget, frames[func] + 528, func)

    def test_budget_file_parses(self):
        settings, budgets = csu.parse_budgets(BUDGETS.read_text(), str(BUDGETS))
        self.assertEqual("GNU", settings["compiler"])
        self.assertEqual("release", settings["build-type"].lower())
        self.assertEqual("x86_64-linux-gnu", settings["target"])
        names = [b[0] for b in budgets]
        # the frames of the per-call path of interpreted code that issue #5852 measured
        for func in ("QoreIRInterpreter::execute", "NormalMethodFunction::evalMethodTmpArgs",
                "StaticMethodFunction::evalMethodTmpArgs", "UserVariantBase::eval"):
            self.assertIn(func, names)
        for _, size, _ in budgets:
            self.assertGreater(size, 0)


class ParseTest(unittest.TestCase):
    def test_su_lines(self):
        sig, size, location = csu.parse_su_line(GCC_SU.splitlines()[0])
        self.assertEqual(512, size)
        self.assertEqual("/src/lib/Function.cpp:10:10", location)
        self.assertTrue(sig.startswith("QoreValue UserVariantBase::eval(const char*"))
        self.assertEqual(("UserVariantBase::eval", 512, "/src/lib/Function.cpp:10:10"),
            csu.parse_su_line(CLANG_SU.strip()))
        self.assertIsNone(csu.parse_su_line("this line is not a frame record"))
        self.assertIsNone(csu.parse_su_line("a:1:1:f()\tbig\tstatic"))

    def test_matching(self):
        sigs = [csu.parse_su_line(l)[0] for l in GCC_SU.splitlines() if csu.parse_su_line(l)]
        hits = [s for s in sigs if csu.matches("NormalMethodFunction::evalMethodTmpArgs", s)]
        self.assertEqual(1, len(hits))
        self.assertIn("const AbstractQoreFunctionVariant**) const", hits[0])
        hits = [s for s in sigs if csu.matches("UserVariantBase::eval", s)]
        self.assertEqual(2, len(hits))
        # template instances, as GCC's .su records and nm name them
        self.assertTrue(csu.matches("tf", "int tf(T) [with T = int]"))
        self.assertTrue(csu.matches("N::K::tbig", "int N::K::tbig<char>(char) [clone .part.0]"))
        self.assertFalse(csu.matches("N::K::tbig", "int N::K::tbigger<char>(char)"))
        self.assertTrue(csu.matches("N::K::big", "N::K::big(int) [clone .part.0]"))
        # a Clang record names the function without its parameters
        self.assertTrue(csu.matches("UserVariantBase::eval", "UserVariantBase::eval"))
        self.assertFalse(csu.matches("UserVariantBase::eval", "UserVariantBase::evalIntern(int)"))

    def test_budget_errors(self):
        good = "@compiler GNU\n@build-type Release\n@target x86_64-linux-gnu\n"
        for bad in ("@compiler\n@build-type Release\n@target t\n100 f\n", good + "big f\n", good + "100 f g\n",
                good + "100 f(int)\n", good + "100 f\n200 f\n", "@build-type Release\n@target t\n100 f\n",
                "@compiler GNU\n@build-type Release\n100 f\n",
                # budgets are for Release builds only
                "@compiler GNU\n@build-type Debug\n@target t\n100 f\n"):
            with self.assertRaises(csu.InputError, msg=bad):
                csu.parse_budgets(bad)
        settings, budgets = csu.parse_budgets(good + "# comment\n\n100 A::f\n")
        self.assertEqual([("A::f", 100, 6)], budgets)

    def test_largest_record_counts(self):
        frames = frames_of(GCC_SU)
        results = csu.check([("UserVariantBase::eval", 700, 1)], frames)
        self.assertEqual(600, results[0][2])

    def test_symbol_names(self):
        self.assertEqual("{anonymous}::K::f",
            csu.symbol_function(csu.Symbol("(anonymous namespace)::K::f(int) [clone .part.0]", ".text", 0, 1).name))
        self.assertEqual("N::K::tbig", csu.symbol_function("int N::K::tbig<char>(char) [clone .part.0]"))
        self.assertEqual("K::big", csu.symbol_function("K::big[abi:cxx11](int) const [clone .part.0]"))
        self.assertEqual("K::f", csu.symbol_function("K::f(int (*)(int), std::map<int, int> const&)"))
        self.assertIsNone(csu.symbol_function("not a function"))

    def test_template_names(self):
        # the template arguments of every scope and ABI tags are ignored, "operator<" is a name
        self.assertEqual("S::h", csu.strip_templates("S<int>::h"))
        self.assertEqual("N::K::f", csu.strip_templates("N::K<std::map<int, int> >::f[abi:cxx11]<char>"))
        self.assertEqual("A::operator<", csu.strip_templates("A::operator<"))
        self.assertEqual("A::operator<<", csu.strip_templates("A::operator<<"))
        self.assertTrue(csu.matches("S::h", "static int S<T>::h(int) [with T = int]"))
        self.assertTrue(csu.matches("T::f", "int T<N>::f(int) [with int N = 1]"))
        self.assertFalse(csu.matches("K::f", "int K::f(int)::<lambda()>"))

    def test_split(self):
        # a .part clone of a budgeted function (any overload or template instance) in the symbol table fails the
        # check as SPLIT; a .cold fragment does not count, nor the .part clone of another function
        su = "/src/d.cpp:15:5:int K::f(int)\t8\tstatic\n"
        cases = (
            ([csu.Symbol("K::f(int) [clone .part.0]"), csu.Symbol("K::f(int)")], "K::f(int) [clone .part.0]"),
            ([csu.Symbol("K::f(long) [clone .part.0]")], "K::f(long) [clone .part.0]"),
            ([csu.Symbol("int K<int>::f<char>(char) [clone .part.0]")], "int K<int>::f<char>(char) [clone .part.0]"),
            ([csu.Symbol("K::f[abi:cxx11](int) [clone .part.0] [clone .constprop.0]")],
                "K::f[abi:cxx11](int) [clone .part.0] [clone .constprop.0]"),
            ([csu.Symbol("K::f(int) [clone .part.0] [clone .cold]"), csu.Symbol("K::f(int) [clone .cold]")], None),
            ([csu.Symbol("K::g(int) [clone .part.0]"), csu.Symbol("XK::f(int) [clone .part.0]")], None),
            ([csu.Symbol("K::f(int) [clone .constprop.0] [clone .isra.0]")], None),
        )
        for symbols, split in cases:
            with build_dir(su) as d:
                b = write_budgets(d, "100 K::f\n")
                with unittest.mock.patch.object(csu, "object_symbols", return_value=symbols):
                    rc, out, _ = run(["--budgets", b, str(d)], allow_no_symbols=False)
            if split:
                self.assertEqual(1, rc, out)
                self.assertRegex(out, r"SPLIT\s+K::f\s+budget\s+100 B: K::f was split by partial inlining")
                self.assertIn(split, out)
            else:
                self.assertEqual(0, rc, out)
                self.assertIn("OK: 1 function(s) within budget", out)

    def test_largest_record(self):
        # the frame is the largest record of the function, all overloads (.constprop and .isra clones are recorded
        # under its name); "0(...)" records are not its
        su = ("/src/A.cpp:16:5:int N::K::big(int)\t576\tstatic\n"
            "/src/A.cpp:16:5:int N::K::big(int)\t8\tstatic\n"
            "/src/A.cpp:16:5:0(int)\t900\tstatic\n"
            "/src/A.cpp:20:5:int N::K::big(int, int)\t600\tstatic\n")
        results = csu.check([("N::K::big", 1, 1)], frames_of(su))
        self.assertEqual(600, results[0][2])
        self.assertIsNone(results[0][4])
        self.assertTrue(csu.is_part_clone("0(int)"))
        self.assertFalse(csu.is_part_clone("int big(int)"))


class CheckTest(unittest.TestCase):
    def test_within_budget(self):
        with build_dir(GCC_SU) as d:
            b = write_budgets(d, "600 UserVariantBase::eval\n896 NormalMethodFunction::evalMethodTmpArgs\n")
            rc, out, _ = run(["--budgets", b, str(d)])
        self.assertEqual(0, rc, out)
        self.assertIn("OK: 2 function(s) within budget", out)

    def test_over_budget(self):
        with build_dir(GCC_SU) as d:
            b = write_budgets(d, "599 UserVariantBase::eval\n896 NormalMethodFunction::evalMethodTmpArgs\n")
            rc, out, _ = run(["--budgets", b, str(d)])
        self.assertEqual(1, rc, out)
        self.assertRegex(out, r"OVER\s+UserVariantBase::eval\s+600 B\s+budget\s+599 B\s+\(\+1\)")
        self.assertIn("FAILED: 1 function(s)", out)

    def test_missing(self):
        with build_dir(GCC_SU) as d:
            b = write_budgets(d, "600 UserVariantBase::eval\n100 QoreIRInterpreter::execute\n")
            rc, out, _ = run(["--budgets", b, str(d)])
        self.assertEqual(1, rc, out)
        self.assertRegex(out, r"MISSING\s+QoreIRInterpreter::execute")

    def test_other_build_skipped(self):
        for compiler, build_type, target in (("Clang", "Release", "x86_64-linux-gnu"),
                ("GNU", "Debug", "x86_64-linux-gnu"), ("GNU", "RelWithDebInfo", "x86_64-linux-gnu"),
                ("GNU", "MinSizeRel", "x86_64-linux-gnu"), ("GNU", "release", "x86_64-alpine-linux-musl")):
            with build_dir(GCC_SU, compiler, build_type, target=target) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n")
                rc, out, _ = run(["--budgets", b, str(d)])
                self.assertEqual(0, rc, out)
                self.assertIn("SKIPPED", out)
                if build_type.lower() != "release":
                    self.assertIn("SKIPPED: not a Release build (build type %s): frame budgets are calibrated for "
                        "Release builds only; per-level growth in debug builds is covered by "
                        "recursion-frame-budget.qtest" % build_type, out)
                else:
                    self.assertNotIn("not a Release build", out)
                # --force checks it anyway
                rc, out, _ = run(["--budgets", b, "--force", str(d)])
                self.assertEqual(1, rc, out)

    def test_compiler_version(self):
        # another major version is skipped unless --force is given
        with build_dir(GCC_SU) as d:
            b = write_budgets(d, "1 UserVariantBase::eval\n",
                "@compiler GNU\n@build-type Release\n@compiler-version 14.1.0\n@target x86_64-linux-gnu\n")
            rc, out, _ = run(["--budgets", b, str(d)])
            self.assertEqual(0, rc, out)
            self.assertIn("SKIPPED", out)
            self.assertIn("compiler version 15.2.0, budgets for major version 14", out)
            rc, out, _ = run(["--budgets", b, "--force", str(d)])
            self.assertEqual(1, rc, out)
        # another minor version of the same major version is checked
        with build_dir(GCC_SU, version="15.1.0") as d:
            b = write_budgets(d, "1 UserVariantBase::eval\n")
            rc, out, _ = run(["--budgets", b, str(d)])
            self.assertEqual(1, rc, out)

    def test_flags(self):
        settings = ("@compiler GNU\n@build-type Release\n@compiler-version 15.2.0\n@target x86_64-linux-gnu\n"
            "@build-type-flags -O3 -DNDEBUG\n@cxx-flags -fno-strict-aliasing -std=c++20\n"
            "@hardening _FORTIFY_SOURCE=3 __CET__=3 __SSP_STRONG__=3\n@ipo 0\n")
        # the same flags in another order are the calibrated build, which is checked
        with build_dir(GCC_SU, build_type_flags="-DNDEBUG -O3", cxx_flags="-std=c++20 -fno-strict-aliasing") as d:
            b = write_budgets(d, "1 UserVariantBase::eval\n", settings)
            rc, out, _ = run(["--budgets", b, str(d)])
            self.assertEqual(1, rc, out)
        # other flags are not: link-time optimization, hardening flags, another optimization level
        for kwargs, text in (({"cxx_flags": "-fno-strict-aliasing -std=c++20 -flto"}, "cxx-flags"),
                ({"cxx_flags": "-O2 -fstack-protector-strong -fno-strict-aliasing -std=c++20"}, "cxx-flags"),
                ({"build_type_flags": "-O2 -DNDEBUG"}, "build-type-flags"),
                # another distribution's GCC with other hardening defaults (Alpine's), link-time optimization, and a
                # multi-config generator, which has no build type at configure time
                ({"hardening": "_FORTIFY_SOURCE=2 __SSP_STRONG__=3"}, "hardening"),
                ({"ipo": "1"}, "link-time optimization"),
                ({"build_type": "multi-config", "build_type_flags": ""}, "build type multi-config")):
            with build_dir(GCC_SU, **kwargs) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n", settings)
                rc, out, _ = run(["--budgets", b, str(d)])
                self.assertEqual(0, rc, out)
                self.assertIn("SKIPPED", out)
                self.assertIn(text, out)

    def test_chunked_or_separate_units_build_skipped(self):
        # the budgets are for a single compilation unit: a chunked (SINGLE_COMPILATION_UNIT_CHUNKS > 1) or
        # separate-units build is reported as not calibrated, unless --force; a configuration without the entry
        # and an explicit single unit are checked
        for single_unit, checked in (("0", False), ("1", True), (None, True)):
            with build_dir(GCC_SU, single_unit=single_unit) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n")
                rc, out, _ = run(["--budgets", b, str(d)])
                if checked:
                    self.assertEqual(1, rc, out)
                    self.assertNotIn("SKIPPED", out)
                else:
                    self.assertEqual(0, rc, out)
                    self.assertIn("SKIPPED: the budgets are not calibrated for this build: libqore is not built as a "
                        "single compilation unit", out)
                    rc, out, _ = run(["--budgets", b, "--force", str(d)])
                    self.assertEqual(1, rc, out)

    def test_input_errors(self):
        with build_dir(GCC_SU, write_config=False) as d:
            b = write_budgets(d, "600 UserVariantBase::eval\n")
            rc, _, err = run(["--budgets", b, str(d)])
            self.assertEqual(2, rc)
            self.assertIn("QORE_STACK_USAGE_REPORT", err)
        with build_dir(None) as d:
            b = write_budgets(d, "600 UserVariantBase::eval\n")
            rc, _, err = run(["--budgets", b, str(d)])
            self.assertEqual(2, rc)
            self.assertIn("no .su files", err)
            rc, _, err = run(["--budgets", str(Path(d) / "none.txt"), str(d)])
            self.assertEqual(2, rc)
            self.assertIn("cannot read", err)

    def test_missing_symbols(self):
        # without the object file of a .su file with records of a budgeted function, the clones that are not at the
        # function's location cannot be found: an error, or a note with --allow-no-symbols
        with build_dir(GCC_SU) as d:
            b = write_budgets(d, "600 UserVariantBase::eval\n")
            rc, out, err = run(["--budgets", b, str(d)], allow_no_symbols=False)
            self.assertEqual(2, rc, out)
            self.assertIn("symbol tables of the object files", err)
            rc, out, _ = run(["--budgets", b, str(d)])
            self.assertEqual(0, rc, out)
            self.assertIn("note: the symbol tables", out)
        # a .su file without records of budgeted functions needs none
        with build_dir("/src/lib/other.cpp:1:1:int other(int)\t8\tstatic\n") as d:
            b = write_budgets(d, "8 another\n")
            rc, out, _ = run(["--budgets", b, str(d)], allow_no_symbols=False)
            self.assertEqual(1, rc, out)
            self.assertIn("MISSING", out)

    def test_dynamic_records(self):
        # "dynamic,bounded" includes the allocation; "dynamic" does not; a function with any "dynamic" record fails
        su = ("/src/lib/a.cpp:1:1:int f(int)\t32\tdynamic\n/src/lib/a.cpp:2:1:int g(int)\t96\tdynamic,bounded\n"
            "/src/lib/a.cpp:3:1:int h(int)\t96\tstatic\n/src/lib/a.cpp:4:1:int h(double)\t16\tdynamic\n")
        self.assertTrue(csu.su_line_dynamic(su.splitlines()[0]))
        self.assertFalse(csu.su_line_dynamic(su.splitlines()[1]))
        self.assertFalse(csu.su_line_dynamic(su.splitlines()[2]))
        self.assertFalse(csu.su_line_dynamic("a.cpp:1:1:int f(int)\t32"))
        results = {r[0]: r for r in csu.check([("f", 100, 1), ("g", 100, 1), ("h", 100, 1)], frames_of(su))}
        self.assertEqual("DYNAMIC", results["f"][5][0])
        self.assertIsNone(results["g"][5])
        self.assertEqual(96, results["g"][2])
        self.assertEqual("DYNAMIC", results["h"][5][0])
        self.assertIn("int h(double)", results["h"][5][1])
        with build_dir(su) as tmp:
            budgets = write_budgets(tmp, "100 f\n100 g\n100 h\n")
            code, out, err = run(["--budgets", str(budgets), str(tmp)])
            self.assertEqual(1, code, out + err)
            self.assertRegex(out, r"DYNAMIC +f ")
            self.assertRegex(out, r"OK +g ")
            self.assertRegex(out, r"DYNAMIC +h ")

    @unittest.skipUnless(*GNU_TOOLCHAIN)
    def test_samples_with_gcc(self):
        # GCC's clones in the samples (examples/test/cmake/stack-usage-samples), compiled with g++ -O3 for the host:
        # the check's result for each function must agree with what the compiler's own output shows, found here
        # independently of the check (see SampleOracle): its frame is the largest of its own records in the .su file,
        # it is SPLIT iff the symbol table has a .part clone of it (not a .cold fragment), FOLDED iff it is only a
        # branch, DYNAMIC iff a record is "dynamic" and not "bounded", OVERLOAD-CALL iff an overload calls another.
        # The byte counts differ between targets and compiler versions, so none is fixed here.
        #
        # The samples were written to produce these shapes with GCC 15 on x86_64: a function that partial inlining
        # splits (also when identical code folding merged its .part clone with another function's, when its head is
        # inlined into all callers, for template instances and members of class templates, with an ABI tag, and next
        # to .cold fragments and .constprop variants), and unsplit functions with .constprop and .isra clones.  That
        # each sample still produces its shape is checked there only; other targets and versions may not split the
        # same functions.
        split = "split"
        whole = "whole"
        expected = {
            "abi-tag.cpp": {"K::big": split, "c3": whole},
            "anonymous-namespace.cpp": {"{anonymous}::K::f": split},
            "cold-fragment.cpp": {"K::f": split, "g": split, "c": whole},
            "folded-into-class-template.cpp": {"S::h": split, "g": split, "z": split, "c3": whole},
            "folded-into-inlined-static-template.cpp": {"tf": split, "z": split, "c2": whole},
            "folded-into-inlined-static.cpp": {"g": split, "z": split, "call": whole},
            "folded-larger-own.cpp": {"K::f": split, "K::z": split, "c": whole},
            "folded-overload.cpp": {"K::f": split, "K::z": split, "Q::g": split, "c": whole},
            "folded-same-arity.cpp": {"K::f": split},
            "inlined-head-zero-record.cpp": {"{anonymous}::L::f": split, "K::f": whole, "call2": whole},
            "member-const-char.cpp": {"K::b": split},
            # an overload split next to one with .constprop/.isra clones; template instances
            "overloads-templates.cpp": {"N::K::big": split, "tf": split, "tf2": whole, "M::K::big": whole,
                "v2": whole},
            # a .part clone with a .constprop variant (member and free function); a static function with a
            # .constprop clone, not split
            "part-constprop.cpp": {"K::f": split, "g": whole},
            "part-constprop-free.cpp": {"K::f": split, "g": split},
        }
        version = subprocess.run(["g++", "-dumpversion"], stdout=subprocess.PIPE, universal_newlines=True).stdout
        calibrated = version.strip().split(".")[0] == "15" and platform.machine() in ("x86_64", "AMD64")
        samples = ROOT / "examples" / "test" / "cmake" / "stack-usage-samples"
        self.assertEqual(sorted(expected), sorted(p.name for p in samples.glob("*.cpp")))
        for name, funcs in expected.items():
            with tempfile.TemporaryDirectory() as tmp:
                tmp = Path(tmp)
                shutil.copy(str(samples / name), str(tmp / name))
                subprocess.run(["g++", "-O3", "-fstack-usage", "-c", name, "-o", name + ".o"], cwd=str(tmp),
                    check=True)
                results = {r[0]: r for r in csu.check([(f, 1, 1) for f in funcs], csu.collect_frames(tmp))}
                oracle = SampleOracle(tmp / (name + ".su"), tmp / (name + ".o"))
                for func, shape in funcs.items():
                    _, _, frame, _, part, problem = results[func]
                    label = "%s: %s: %r" % (name, func, results[func])
                    # a function without records (its head inlined into all callers) has no frame of its own
                    records = oracle.records(func)
                    self.assertEqual(max(size for size, _ in records) if records else None, frame, label)
                    parts = oracle.part_clones(func)
                    if parts:
                        self.assertIn(part, parts, label)
                    else:
                        self.assertIsNone(part, label)
                    self.assertEqual(oracle.status(func), problem[0] if problem else None, label)
                    if calibrated:
                        self.assertEqual(shape == split, bool(parts), label)
                        # none of the samples is meant to be FOLDED, DYNAMIC or have an OVERLOAD-CALL
                        self.assertIsNone(problem, label)


# markers of a branch target and padding, which are not part of what a function does
MARKERS = ("endbr64", "endbr32", "bti", "paciasp", "hint")


class SampleOracle:
    """What the compiler's output for a sample shows about its functions, found from the .su file and objdump without
    the check's code: the expected results of the check"""

    def __init__(self, su_path, obj):
        self.su = []
        for line in su_path.read_text().splitlines():
            fields = line.split("\t")
            signature = fields[0].split(":", 3)[3]
            self.su.append((signature, int(fields[1]), fields[2].split(",")))
        out = subprocess.run(["objdump", "-t", str(obj)], stdout=subprocess.PIPE, universal_newlines=True,
            check=True).stdout
        # "address flags section<TAB>size name" lines of functions: (mangled, section, address, size)
        table = []
        for line in out.splitlines():
            m = re.match(r"^([0-9a-f]+) .{7} (\S+)\t([0-9a-f]+) +(?:\.hidden )?(\S+)$", line)
            if m and " F " in line:
                table.append((m.group(4), m.group(2), int(m.group(1), 16), int(m.group(3), 16)))
        self.demangled = {}
        self.demangle([t[0] for t in table])
        # (mangled, demangled, size, section, address) of each function in the symbol table
        self.symbols = [(t[0], self.demangled[t[0]], t[3], t[1], t[2]) for t in table]
        self.obj = obj

    def demangle(self, names):
        # the ELF names have no platform underscore: -n keeps a c++filt that strips one by default from leaving them
        # mangled
        names = [n for n in names if n not in self.demangled]
        if names:
            out = subprocess.run(["c++filt", "-n"] + names, stdout=subprocess.PIPE, universal_newlines=True,
                check=True).stdout
            for n, d in zip(names, out.splitlines()):
                self.demangled[n] = d.replace("(anonymous namespace)", "{anonymous}")

    @staticmethod
    def untemplated(text):
        """text without template arguments, ABI tags and the return type"""
        while True:
            stripped = re.sub(r"<[^<>]*>", "", text)
            if stripped == text:
                break
            text = stripped
        return re.sub(r"\[abi:\w+\]", "", text)

    def is_function(self, func, name):
        """True if name (a .su signature or a demangled symbol) is one of func, a clone of it included"""
        return re.search(r"(^|[\s*&])%s\(" % re.escape(func), self.untemplated(name)) is not None

    def records(self, func):
        """(bytes, qualifiers) of each record of func; a record of a .part clone ("0(...)") is not its own"""
        return [(size, quals) for signature, size, quals in self.su
            if not re.match(r"^\d+\(", signature) and self.is_function(func, signature)]

    def part_clones(self, func):
        return [s[1] for s in self.symbols if self.is_function(func, s[1]) and "[clone .part." in s[1]
            and ".cold" not in s[1]]

    def functions(self, func):
        """(mangled, demangled, size, section, address) of func's overloads (not clones)"""
        return [s for s in self.symbols if self.is_function(func, s[1]) and "[clone " not in s[1]]

    def instructions(self, mangled):
        """[mnemonic, operands, demangled target or None] of each instruction of a function"""
        out = subprocess.run(["objdump", "-dr", "--no-show-raw-insn", "--disassemble=" + mangled, str(self.obj)],
            stdout=subprocess.PIPE, universal_newlines=True, check=True).stdout
        rv = []
        for line in out.splitlines():
            m = re.match(r"^\s*[0-9a-f]+:\s+(R_\S+)\s+(\S+?)([+-]0x[0-9a-f]+)?$", line)
            if m:
                target = m.group(2)
                if target.startswith("."):
                    # a section: the function at the offset, which x86_64 PC-relative relocations give less 4
                    offset = (int(m.group(3), 16) if m.group(3) else 0) + (4 if m.group(1).startswith("R_X86_64_P")
                        else 0)
                    found = [s[0] for s in self.symbols if s[3] == target and s[4] == offset]
                    target = found[0] if found else target
                rv[-1][2] = target
                continue
            m = re.match(r"^\s*[0-9a-f]+:\s+([a-z][a-z0-9.]*)\s*(.*)$", line)
            if m and m.group(1) not in MARKERS and not m.group(1).startswith("nop"):
                target = re.search(r"<([^+>]*)(\+0x[0-9a-f]+)?>\s*$", m.group(2))
                rv.append([m.group(1), m.group(2), target.group(1) if target else None])
        self.demangle([i[2] for i in rv if i[2]])
        for i in rv:
            if i[2]:
                i[2] = self.demangled[i[2]]
        return rv

    def status(self, func):
        """the status that the check gives func, or None"""
        if any("dynamic" in quals and "bounded" not in quals for _, quals in self.records(func)):
            return "DYNAMIC"
        for mangled, _, size, _, _ in self.functions(func):
            insns = [i for i in self.instructions(mangled) if not (i[0] in ("call", "callq")
                and i[2] in ("__fentry__", "mcount", "_mcount", "__mcount"))]
            if len(insns) == 3 and insns[0][0] == "sub" and insns[1][0] == "add" and insns[0][1] == insns[1][1] \
                    and insns[0][1].endswith(",%rsp"):
                insns = insns[2:]
            # not a branch to another overload of func (or a clone of one), whose frame is charged already
            if size <= 64 and len(insns) == 1 and insns[0][0] in ("jmp", "jmpq", "b") \
                    and not (insns[0][2] and self.is_function(func, insns[0][2])):
                return "FOLDED"
        # calls between overloads, from clones and .cold fragments, to clones; a .part clone is SPLIT
        unclone = lambda name: re.sub(r"\s*\[clone [^\]]*\]", "", name)
        for mangled, demangled, _, _, _ in self.symbols:
            if not self.is_function(func, demangled) or "[clone .part." in demangled:
                continue
            for i in self.instructions(mangled):
                if i[0] in ("call", "callq", "bl") and i[2] and self.is_function(func, i[2]) \
                        and "[clone .part." not in i[2] and unclone(i[2]) != unclone(demangled):
                    return "OVERLOAD-CALL"
        return None


# a body that GCC compiles to the same code wherever it is used, so that identical code folding merges its copies
ICF_BODY = """
    char buf[1000]; memset(buf, x, sizeof buf); use(buf); use(buf + 1); use(buf + 9);
    for (int i = 0; i < x; ++i) { char b2[300]; memset(b2, i, sizeof b2); use(b2); use(b2 + 1); }
    use(buf + 4); use(buf + 5); return buf[9];
"""

# a member of a class merged into an identical one (the wrapper is "endbr64; jmp A::a(int)"), static functions whose
# addresses are taken (also merged, as wrappers, not aliases), and one with different code (not merged)
FOLDED_CPP = """
#include <cstring>
extern void use(char*);
struct A { static int a(int x); };
struct B { static int b(int x); };
int A::a(int x) {%(body)s}
int B::b(int x) {%(body)s}
static int sa(int x) {%(body)s}
static int sb(int x) {%(body)s}
int (*pa)(int) = sa;
int (*pb)(int) = sb;
int other(int x) { char buf[100]; memset(buf, x, sizeof buf); use(buf); return buf[x]; }
""" % {"body": ICF_BODY}

# variable-length arrays and alloca(): "dynamic" records; a VLA with a known bound: "dynamic,bounded"
DYNAMIC_CPP = """
#include <cstring>
extern void use(char*);
int vla(int x) { char big[x * 100]; memset(big, x, x * 100); use(big); return big[3]; }
int dyn_alloca(int x) { char* p = (char*)__builtin_alloca(x); memset(p, x, x); use(p); return p[3]; }
int fixed(int x) { char buf[100]; memset(buf, x, sizeof buf); use(buf); return buf[3]; }
"""

# static functions merged by identical code folding, compiled with -ffunction-sections: the wrapper of sb branches to
# the section of sa
LOCAL_FOLDED_CPP = """
#include <cstring>
extern void use(char*);
static int sa(int x) {%(body)s}
static int sb(int x) {%(body)s}
int (*pa)(int) = sa;
int (*pb)(int) = sb;
""" % {"body": ICF_BODY}

# K::f(int) calls K::f(double, int) with a constant, so that GCC calls a .constprop clone of it, which is the only
# symbol of that overload (internal linkage)
OVERLOAD_CLONE_CPP = """
#include <cstring>
extern void use(char*);
namespace { struct K { static int f(int x); static int f(double x, int y); }; }
__attribute__((noinline)) int K::f(double x, int y) { char buf[500]; memset(buf, (int)x + y, sizeof buf); use(buf);
    return buf[3]; }
int K::f(int x) { char buf[600]; memset(buf, x, sizeof buf); use(buf); int r = f((double)x, 7); use(buf + r);
    return buf[r] + r; }
int entry(int x) { return K::f(x) + 1; }
"""

# K::f(int) calls K::f(double) only on a path that calls a cold function, which GCC moves into a .cold fragment
OVERLOAD_COLD_CPP = """
#include <cstring>
extern void use(char*);
extern void report(int) __attribute__((cold));
namespace { struct K { static int f(int x); static int f(double x); }; }
__attribute__((noinline)) int K::f(double x) { char buf[500]; memset(buf, (int)x, sizeof buf); use(buf);
    return buf[3]; }
int K::f(int x) {
    char buf[600]; memset(buf, x, sizeof buf); use(buf);
    if (x == 12345) { report(x); int r = f((double)x); use(buf + r); return r; }
    use(buf + 1); return buf[x & 63];
}
int entry(int x) { return K::f(x) + 1; }
"""

# an overload that only forwards to another overload of the same function: "endbr64; jmp K::f(char const*)"
FORWARDING_OVERLOAD_CPP = """
#include <cstring>
extern void use(char*);
struct K { static int f(const char* p); static int f(char* p); };
int K::f(const char* p) { char buf[600]; memset(buf, *p, sizeof buf); use(buf); return buf[*p & 63]; }
int K::f(char* p) { return f((const char*)p); }
int g(const char* p) { return K::f(p); }
"""

# overloads: K::f(int) calls K::f(double) and uses the result (both frames on the stack); K::g(int) only branches to
# K::g(double) (a tail call, which reuses the frame)
OVERLOAD_CPP = """
#include <cstring>
extern void use(char*);
struct K {
    static int f(int x);
    static int f(double x);
    static int g(int x);
    static int g(double x);
};
__attribute__((noinline)) int K::f(double x) { char buf[500]; memset(buf, (int)x, sizeof buf); use(buf);
    return buf[3]; }
int K::f(int x) { char buf[600]; memset(buf, x, sizeof buf); use(buf); int r = f((double)x); use(buf + r);
    return buf[r] + r; }
__attribute__((noinline)) int K::g(double x) { char buf[500]; memset(buf, (int)x + 1, sizeof buf); use(buf);
    return buf[4]; }
int K::g(int x) { return g((double)(x + 1)); }
"""


@unittest.skipUnless(*GNU_TOOLCHAIN)
class ObjectCodeTest(unittest.TestCase):
    """Functions compiled with g++ -O3 whose records do not show their stack use"""

    def compile(self, tmp, source, flags=()):
        (tmp / "t.cpp").write_text(source)
        subprocess.run(["g++", "-O3", "-fstack-usage"] + list(flags) + ["-c", "t.cpp", "-o", "t.cpp.o"], cwd=str(tmp),
            check=True)

    def check(self, source, funcs, flags=()):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            self.compile(tmp, source, flags)
            return {r[0]: r for r in csu.check([(f, 100000, 1) for f in funcs], csu.collect_frames(tmp))}

    def test_agrees_with_compiler_output(self):
        # on any target: the check's results for these sources agree with the compiler's output (see SampleOracle);
        # the tests below check the results themselves where the code GCC emits is known
        folded = ["A::a", "B::b", "sa", "sb", "other"]
        cases = [(FOLDED_CPP, folded, ()), (FOLDED_CPP, folded, ("-ffunction-sections",)),
            (FOLDED_CPP, folded, ("-fpatchable-function-entry=8",)), (DYNAMIC_CPP, ["vla", "dyn_alloca", "fixed"], ()),
            (OVERLOAD_CPP, ["K::f", "K::g"], ()), (OVERLOAD_CLONE_CPP, ["{anonymous}::K::f", "entry"], ()),
            (OVERLOAD_COLD_CPP, ["{anonymous}::K::f", "entry"], ()), (FORWARDING_OVERLOAD_CPP, ["K::f", "g"], ())]
        if platform.machine() in ("x86_64", "AMD64"):
            cases.append((FOLDED_CPP, folded, ("-pg", "-mfentry")))
        for source, funcs, flags in cases:
            with tempfile.TemporaryDirectory() as tmp:
                tmp = Path(tmp)
                self.compile(tmp, source, flags)
                results = {r[0]: r for r in csu.check([(f, 100000, 1) for f in funcs], csu.collect_frames(tmp))}
                oracle = SampleOracle(tmp / "t.cpp.su", tmp / "t.cpp.o")
                statuses = set()
                for func in funcs:
                    _, _, frame, _, part, problem = results[func]
                    label = "%s %s: %r" % (" ".join(flags), func, results[func])
                    records = oracle.records(func)
                    self.assertEqual(max(size for size, _ in records) if records else None, frame, label)
                    self.assertEqual(bool(oracle.part_clones(func)), part is not None, label)
                    status = oracle.status(func)
                    self.assertEqual(status, problem[0] if problem else None, label)
                    statuses.add(status)
                # each source has functions the check passes
                self.assertIn(None, statuses, source)

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the wrapper of identical code folding is that of "
        "x86_64 (endbr64; jmp)")
    def test_folded(self):
        results = self.check(FOLDED_CPP, ["A::a", "B::b", "sa", "sb", "other"])
        # the record of a merged function is that of its wrapper (a few bytes), not of the code it runs
        self.assertLess(results["B::b"][2], 64)
        # the advice names the budget as the budget file takes it: the function's name without its parameters
        self.assertEqual(("FOLDED", "B::b runs entirely in the frame of A::a(int) (merged into it by identical code "
            "folding, or a function that only forwards to it); budget A::a or make the bodies differ"),
            results["B::b"][5])
        # static functions whose addresses are taken: wrappers of the same function
        for func in ("sa", "sb"):
            self.assertEqual("FOLDED", results[func][5][0], results[func])
            self.assertIn("%s runs entirely in the frame of A::a(int) " % func, results[func][5][1])
        for func in ("A::a", "other"):
            self.assertIsNone(results[func][5], results[func])
        # the status is printed, and the check fails
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            self.compile(tmp, FOLDED_CPP)
            (tmp / "stack-usage-config.txt").write_text("compiler=GNU\nbuild-type=Release\ntarget=x86_64-linux-gnu\n")
            budgets = tmp / "b.txt"
            budgets.write_text("@compiler GNU\n@build-type Release\n@target x86_64-linux-gnu\n100000 A::a\n64 B::b\n")
            code, out, err = run(["--budgets", str(budgets), str(tmp)], allow_no_symbols=False)
            self.assertEqual(1, code, out + err)
            self.assertRegex(out, r"FOLDED +B::b +budget +64 B: B::b runs entirely in the frame of A::a\(int\) "
                r"\(merged into it by identical code folding, or a function that only forwards to it\); budget A::a "
                r"or make the bodies differ")
            self.assertRegex(out, r"OK +A::a ")
            # the budget that the advice names is one the budget file takes
            csu.parse_budgets("@compiler GNU\n@build-type Release\n@target t\n100 A::a\n")

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the forwarding branch of x86_64 (endbr64; jmp)")
    def test_forwarding_overload(self):
        # K::f(char*) only branches to K::f(const char*), whose frame is charged to K::f already: not FOLDED; g()
        # only branches to K::f, another function: FOLDED
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            self.compile(tmp, FORWARDING_OVERLOAD_CPP)
            cache = {}
            symbols = {sym.name: sym for sym in csu.object_symbols(tmp / "t.cpp.su", cache)}
            self.assertEqual("K::f(char const*)", csu.wrapper_target(symbols["K::f(char*)"], cache))
            results = {r[0]: r for r in csu.check([("K::f", 100000, 1), ("g", 100000, 1)], csu.collect_frames(tmp))}
        self.assertIsNone(results["K::f"][5], results["K::f"])
        self.assertGreater(results["K::f"][2], 600)
        self.assertEqual("FOLDED", results["g"][5][0] if results["g"][5] else None, results["g"])
        self.assertIn("g runs entirely in the frame of K::f(char const*)", results["g"][5][1])

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the wrapper of identical code folding is that of "
        "x86_64 (endbr64; jmp)")
    def test_folded_section_relocation(self):
        # with -ffunction-sections, the branch of a static function's wrapper refers to the section of the function it
        # was merged into (".text._ZL2sai"), which is resolved to that function
        results = self.check(LOCAL_FOLDED_CPP, ["sa", "sb"], ("-ffunction-sections",))
        self.assertEqual(("FOLDED", "sb runs entirely in the frame of sa(int) (merged into it by identical code "
            "folding, or a function that only forwards to it); budget sa or make the bodies differ"), results["sb"][5])
        self.assertIsNone(results["sa"][5], results["sa"])

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the wrapper of identical code folding is that of "
        "x86_64 (endbr64; jmp)")
    def test_folded_instrumented(self):
        # wrappers with the padding of -fpatchable-function-entry (larger than 16 bytes) and with the profiling call
        # of -pg -mfentry (and the stack alignment around it)
        for flags in (("-fpatchable-function-entry=8",), ("-pg", "-mfentry")):
            results = self.check(FOLDED_CPP, ["A::a", "B::b", "sb", "other"], flags)
            for func in ("B::b", "sb"):
                self.assertEqual("FOLDED", results[func][5][0] if results[func][5] else None, (flags, results[func]))
                self.assertIn("in the frame of A::a(int)", results[func][5][1])
            for func in ("A::a", "other"):
                self.assertIsNone(results[func][5], (flags, results[func]))

    def test_dynamic(self):
        results = self.check(DYNAMIC_CPP, ["vla", "dyn_alloca", "fixed"])
        for func in ("vla", "dyn_alloca"):
            self.assertEqual("DYNAMIC", results[func][5][0], results[func])
            self.assertIn("known only at run time", results[func][5][1])
        self.assertIsNone(results["fixed"][5], results["fixed"])

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64", "aarch64", "arm64"), "x86_64 and aarch64 calls")
    def test_overload_call(self):
        results = self.check(OVERLOAD_CPP, ["K::f", "K::g"])
        self.assertEqual(("OVERLOAD-CALL", "K::f(int) calls K::f(double): both frames are on the stack, while the "
            "budget is checked against the larger; budget the sum or avoid the call"), results["K::f"][5])
        # a tail call
        self.assertIsNone(results["K::g"][5], results["K::g"])

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the clones that GCC makes on x86_64")
    def test_overload_call_clone(self):
        # K::f(int) calls the .constprop clone of K::f(double, int), the only symbol of that overload
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            self.compile(tmp, OVERLOAD_CLONE_CPP)
            symbols = [sym.name for sym in csu.object_symbols(tmp / "t.cpp.su", {})]
            self.assertIn("{anonymous}::K::f(double, int) [clone .constprop.0]", symbols)
            self.assertNotIn("{anonymous}::K::f(double, int)", symbols)
            results = {r[0]: r for r in csu.check([("{anonymous}::K::f", 100000, 1)], csu.collect_frames(tmp))}
        self.assertEqual(("OVERLOAD-CALL", "{anonymous}::K::f(int) calls {anonymous}::K::f(double, int) [clone "
            ".constprop.0]: both frames are on the stack, while the budget is checked against the larger; budget the "
            "sum or avoid the call"), results["{anonymous}::K::f"][5])

    @unittest.skipUnless(platform.machine() in ("x86_64", "AMD64"), "the .cold fragments that GCC makes on x86_64")
    def test_overload_call_from_cold_fragment(self):
        # only the .cold fragment of K::f(int) (the path that calls a cold function) calls K::f(double)
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            self.compile(tmp, OVERLOAD_COLD_CPP)
            cache = {}
            symbols = {sym.name: sym for sym in csu.object_symbols(tmp / "t.cpp.su", cache)}
            cold = symbols["{anonymous}::K::f(int) [clone .cold]"]
            hot = symbols["{anonymous}::K::f(int)"]
            callee = lambda sym: [t for m, _, t in csu.disassemble(sym, cache) if m in csu.CALLS and t
                and "K::f(double)" in t]
            self.assertTrue(callee(cold))
            self.assertFalse(callee(hot))
            results = {r[0]: r for r in csu.check([("{anonymous}::K::f", 100000, 1)], csu.collect_frames(tmp))}
        problem = results["{anonymous}::K::f"][5]
        self.assertEqual("OVERLOAD-CALL", problem[0] if problem else None, results["{anonymous}::K::f"])
        self.assertTrue(problem[1].startswith("{anonymous}::K::f(int) calls {anonymous}::K::f(double)"), problem)


if __name__ == "__main__":
    unittest.main()
