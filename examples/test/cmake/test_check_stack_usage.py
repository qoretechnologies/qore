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
  with another compiler or major version, or of another build type, is skipped and one with other flags or another
  target (C library) fails as MISCALIBRATED, unless --force is given, and a build directory without the
  configuration that QORE_STACK_USAGE_REPORT writes, or without .su files, is an input error;
- a Release build of a target without a budget file is skipped (UNCALIBRATED-TARGET), not checked against the file
  of another target;
- a function with records but no function in the symbol tables that were read fails as NO-SYMBOL, and one whose code
  is not disassembled as NO-CODE.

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
        hardening="_FORTIFY_SOURCE=3 __CET__=3 __SSP_STRONG__=3", ipo="0", single_unit=None, split=None):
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
            if split is not None:
                with (tmp / "stack-usage-config.txt").open("a") as f:
                    f.write("single-compilation-unit-split=%s\n" % split)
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


# the frames that check-stack-usage.py reported for release builds of libqore in CI's arm64 images (GCC 15.2;
# qore#8725): Ubuntu (aarch64-linux-gnu; a single compilation unit, not split, on 6b372700ec) and Alpine
# (aarch64-alpine-linux-musl)
ARM64_RELEASE_FRAMES = {
    "aarch64-linux-gnu": {
        "QoreIRInterpreter::execute": 3600, "tryExecuteInterpreterInlineIRFunction": 832,
        "tryExecuteInterpreterInlineIRStaticMethod": 832, "evalAndRef": 64, "AbstractQoreNode::eval": 64,
        "AbstractMethodCallNode::exec": 160, "AbstractMethodCallNode::execByNameTmpArgsDispatchEntry": 192,
        "NormalMethodFunction::evalMethodTmpArgs": 800, "StaticMethodFunction::evalMethodTmpArgs": 800,
        "qore_method_private::evalNormalVariant": 800, "UserMethodVariant::evalMethod": 32,
        "UserVariantBase::eval": 384, "UserClosureVariant::evalClosure": 416, "UserVariantBase::evalTiered": 288,
        "UserVariantBase::evalIntern": 112, "QoreFunction::evalFunction": 976, "QoreFunction::evalFunctionTmpArgs": 976,
        "UserFunctionVariant::evalFunction": 0, "FunctionCallNode::evalImpl": 80, "StaticMethodCallNode::evalImpl": 176,
        "StatementBlock::execIntern": 112, "StatementBlock::execImpl": 160, "AbstractStatement::exec": 320,
        "ReturnStatement::execImpl": 144,
    },
}
# Alpine: the frames of build.sh's split single compilation unit (SINGLE_COMPILATION_UNIT_SPLIT), as
# build-alpine-arm64 builds and checks it, on ca064267a5 (qore#8725), from which its budgets are made
ARM64_RELEASE_FRAMES["aarch64-alpine-linux-musl"] = dict(ARM64_RELEASE_FRAMES["aarch64-linux-gnu"],
    **{"UserMethodVariant::evalMethod": 64, "UserVariantBase::evalIntern": 128, "AbstractStatement::exec": 320,
       "ReturnStatement::execImpl": 144, "StatementBlock::execImpl": 192,
       "NormalMethodFunction::evalMethodTmpArgs": 816, "StaticMethodFunction::evalMethodTmpArgs": 816,
       "qore_method_private::evalNormalVariant": 816, "UserVariantBase::evalTiered": 304,
       "QoreFunction::evalFunction": 960, "UserClosureVariant::evalClosure": 416, "UserVariantBase::eval": 384})
# the budget files made from their frames with the margin of the rule (budget_margin()), not kept from an earlier
# calibration
EXACT_ARM64_BUDGETS = ("aarch64-alpine-linux-musl",)
# the frames of the x86_64 budgets as measured on 6b372700ec (glibc, GCC 15.2, release, in CI's build-perf image)
X86_RELEASE_FRAMES = {
    "QoreIRInterpreter::execute": 3664, "tryExecuteInterpreterInlineIRFunction": 848,
    "tryExecuteInterpreterInlineIRStaticMethod": 848, "evalAndRef": 64, "AbstractQoreNode::eval": 64,
    "AbstractMethodCallNode::exec": 176, "AbstractMethodCallNode::execByNameTmpArgsDispatchEntry": 224,
    "NormalMethodFunction::evalMethodTmpArgs": 832, "StaticMethodFunction::evalMethodTmpArgs": 832,
    "qore_method_private::evalNormalVariant": 800, "UserMethodVariant::evalMethod": 48,
    "UserVariantBase::eval": 400, "UserClosureVariant::evalClosure": 432, "UserVariantBase::evalTiered": 304,
    "UserVariantBase::evalIntern": 112, "QoreFunction::evalFunction": 992, "QoreFunction::evalFunctionTmpArgs": 1008,
    "UserFunctionVariant::evalFunction": 32, "FunctionCallNode::evalImpl": 96, "StaticMethodCallNode::evalImpl": 192,
    "StatementBlock::execIntern": 112, "StatementBlock::execImpl": 144, "AbstractStatement::exec": 320,
    "ReturnStatement::execImpl": 144,
}


def budget_margin(func, frame):
    """Returns the margin of the budget files' rule: 64 bytes for QoreIRInterpreter::execute, 32 for the inline calls,
    else 5% of the frame rounded up to 16 bytes, at least 32"""
    if func == "QoreIRInterpreter::execute":
        return 64
    if func.startswith("tryExecuteInterpreterInlineIR"):
        return 32
    return max(32, -(-frame // 20 // 16) * 16)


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
        # a target has one file for each compiler and major version, which is chosen for a build of that compiler
        files = sorted((ROOT / "tools").glob("stack-usage-budgets*.txt"))
        targets = {}
        names = None
        for path in files:
            settings, budgets = csu.parse_budgets(path.read_text(), str(path))
            key = (settings["target"], settings["compiler"], csu.compiler_major(settings.get("compiler-version")))
            self.assertNotIn(key, targets, path)
            targets[key] = path
            if names is None:
                names = [b[0] for b in budgets]
            self.assertEqual(names, [b[0] for b in budgets], path)
            self.assertEqual(path, csu.select_budgets(settings["target"], compiler=settings["compiler"],
                version=settings.get("compiler-version")))
            # the file of macOS names its compiler and major version, as there can be one for each
            if "darwin" in settings["target"]:
                self.assertEqual("stack-usage-budgets-%s-clang%s.txt" % (settings["target"],
                    csu.compiler_major(settings["compiler-version"])), path.name)
        self.assertEqual(sorted(["x86_64-linux-gnu", "aarch64-linux-gnu", "aarch64-alpine-linux-musl",
            "arm64-apple-darwin"]), sorted(set(k[0] for k in targets)))
        self.assertEqual(csu.DEFAULT_BUDGETS, csu.select_budgets("powerpc64le-linux-gnu"))

    def test_arm64_calibration(self):
        # the release frames measured in CI's arm64 images pass their target's budgets (chosen by the target of the
        # build), by the margin of the budgets
        for target, frames in ARM64_RELEASE_FRAMES.items():
            su = "".join("/src/lib/x.cpp:%d:1:int %s(int)\t%d\tstatic\n" % (i, f, size)
                for i, (f, size) in enumerate(sorted(frames.items()), 1))
            # the build of the target's CI job, whose split of the single compilation unit its budget file records
            split = csu.parse_budgets(csu.select_budgets(target).read_text())[0]["single-compilation-unit-split"]
            with build_dir(su, target=target, hardening=ARM64_HARDENING[target], split=split) as d:
                rc, out, _ = run([str(d)])
                self.assertEqual(0, rc, out)
                self.assertIn("for %s; budgets calibrated for GNU, Release build for %s" % (target, target), out)
                self.assertIn("OK: 24 function(s) within budget", out)
                # the x86_64 budgets, given with --budgets, do not check an arm64 build (only the budgets of its own
                # target do): the build fails as MISCALIBRATED for them
                rc, out, _ = run(["--budgets", str(csu.DEFAULT_BUDGETS), str(d)])
                self.assertEqual(1, rc, out)
                self.assertIn("stack usage: FAILED: MISCALIBRATED: ", out)
                self.assertIn("target %s, budgets for x86_64-linux-gnu" % target, out)
                self.assertNotIn("within budget", out)
            settings, budgets = csu.parse_budgets(csu.select_budgets(target).read_text())
            for func, budget, _ in budgets:
                # within the budget, which is at most the larger frame of the two targets plus the margin of the
                # budget files (budget_margin()): a frame that is smaller than when its budget was set is the frame
                # plus that margin, and a budget is never raised to keep the margin of a frame that grew (but in
                # EXACT_ARM64_BUDGETS); one array of 528 bytes more in a frame fails
                larger = max(f[func] for f in ARM64_RELEASE_FRAMES.values())
                self.assertLessEqual(frames[func], budget, func)
                self.assertLessEqual(budget, larger + budget_margin(func, larger), func)
                self.assertLess(budget, frames[func] + 528, func)
                if target in EXACT_ARM64_BUDGETS:
                    # the frame plus the margin: no frame of the build that CI checks is at its budget
                    self.assertEqual(frames[func] + budget_margin(func, frames[func]), budget, func)

    def test_ci_jobs(self):
        # the jobs that check budgets (test-macos, build-perf, and build-alpine-arm64 with build.sh) fail a build that
        # their budgets are not calibrated for (the default, which no option turns off but --force), and skip a target
        # or compiler major version without budgets with 77, which their summary shows as skipped (with 0, a suite run
        # with qore_ci_suite shows a skip as passed)
        docker = ROOT / "examples" / "test" / "docker_test"
        for script, skippable in (("test-macos.sh", True), ("build-perf.sh", True), ("build.sh", True)):
            text = re.sub(r"\\\n\s*", " ", (docker / script).read_text())
            calls = [line for line in text.splitlines() if "check-stack-usage.py" in line
                and not line.lstrip().startswith("#")]
            self.assertEqual(1, len(calls), script)
            # the option of strict calibration is gone: strict calibration is the default (an unknown option would
            # be a usage error, exit status 2)
            self.assertNotIn("--force", calls[0])
            self.assertNotIn("--strict-calibration", calls[0])
            self.assertEqual(skippable, "--skip-exit-code 77" in calls[0], calls[0])
            self.assertEqual(skippable, calls[0].lstrip().startswith("qore_ci_suite_skippable "), calls[0])

    def test_budget_files_record_the_split_of_their_builds(self):
        # every budget file records whether libqore was compiled as a split single compilation unit
        # (SINGLE_COMPILATION_UNIT_SPLIT): build.sh (build-alpine-arm64) splits it, build-perf.sh and test-macos.sh do
        # not, and the aarch64 glibc budgets were measured without the split (qore#8725)
        docker = ROOT / "examples" / "test" / "docker_test"
        tools = ROOT / "tools"
        expected = {"stack-usage-budgets.txt": "0", "stack-usage-budgets-aarch64-alpine-linux-musl.txt": "1",
            "stack-usage-budgets-aarch64-linux-gnu.txt": "0", "stack-usage-budgets-arm64-apple-darwin-clang17.txt": "0",
            "stack-usage-budgets-arm64-apple-darwin-clang21.txt": "0"}
        self.assertEqual(sorted(expected), sorted(p.name for p in tools.glob("stack-usage-budgets*.txt")))
        for name, split in expected.items():
            settings, _ = csu.parse_budgets((tools / name).read_text(), name)
            self.assertEqual(split, settings.get("single-compilation-unit-split"), name)
        # the scripts of the CI jobs that check them configure the build so
        for script, names in (("build.sh", ["stack-usage-budgets-aarch64-alpine-linux-musl.txt"]),
                ("build-perf.sh", ["stack-usage-budgets.txt"]),
                ("test-macos.sh", ["stack-usage-budgets-arm64-apple-darwin-clang17.txt",
                    "stack-usage-budgets-arm64-apple-darwin-clang21.txt"])):
            text = (docker / script).read_text()
            configured = "1" if re.search(r"(?m)^[^#\n]*-DSINGLE_COMPILATION_UNIT_SPLIT=ON", text) else "0"
            for name in names:
                self.assertEqual(expected[name], configured, "%s checks %s" % (script, name))
        # CMake writes the entries of cmake/QoreStackUsageConfig.cmake (StackUsageUnitEntriesTest) into
        # stack-usage-config.txt
        cmake = (ROOT / "CMakeLists.txt").read_text()
        self.assertRegex(cmake, r"(?m)^[ \t]*qore_stack_usage_unit_entries\(_qore_stack_usage_units\)")
        write = re.search(r'(?ms)^[ \t]*file\(WRITE "\$\{CMAKE_BINARY_DIR\}/stack-usage-config\.txt"(.*?)\)\s*$', cmake)
        self.assertIsNotNone(write, "CMakeLists.txt writes stack-usage-config.txt")
        self.assertIn('"${_qore_stack_usage_units}"', write.group(1))
        # the entries come only from the module, never written literally
        self.assertNotIn("single-compilation-unit", write.group(1))

    def test_x86_budgets_follow_the_margin_rule(self):
        # the measured x86_64 frames fit their budgets, which are at most the frame plus the margin of the rule (a
        # budget is never raised to keep the margin of a frame that grew); one array of 528 bytes more fails
        _, budgets = csu.parse_budgets(BUDGETS.read_text(), str(BUDGETS))
        self.assertEqual(sorted(X86_RELEASE_FRAMES), sorted(b[0] for b in budgets))
        for func, budget, _ in budgets:
            frame = X86_RELEASE_FRAMES[func]
            self.assertLessEqual(frame, budget, func)
            self.assertLessEqual(budget, frame + budget_margin(func, frame), func)
            self.assertLess(budget, frame + 528, func)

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


@unittest.skipUnless(shutil.which("cmake"), "needs cmake")
class StackUsageUnitEntriesTest(unittest.TestCase):
    """The entries of stack-usage-config.txt that cmake/QoreStackUsageConfig.cmake makes from the build's
    SINGLE_COMPILATION_UNIT, SINGLE_COMPILATION_UNIT_CHUNKS and SINGLE_COMPILATION_UNIT_SPLIT (qore#8725), run with
    cmake -P as CMakeLists.txt runs it in its QORE_STACK_USAGE_REPORT block"""

    def entries(self, **variables):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "entries.txt"
            script = Path(tmp) / "entries.cmake"
            script.write_text("".join('set(%s "%s")\n' % item for item in variables.items())
                + 'include("%s/cmake/QoreStackUsageConfig.cmake")\n' % ROOT.as_posix()
                + "qore_stack_usage_unit_entries(entries)\n"
                + 'file(WRITE "%s" "${entries}")\n' % out.as_posix())
            r = subprocess.run(["cmake", "-P", str(script)], capture_output=True, text=True, timeout=60)
            self.assertEqual(0, r.returncode, r.stdout + r.stderr)
            self.assertEqual("", r.stderr)
            text = out.read_text()
        # exactly the two entries, each on a line of its own, as the checker reads them
        self.assertEqual(["single-compilation-unit", "single-compilation-unit-split"],
            [line.split("=", 1)[0] for line in text.splitlines()])
        self.assertTrue(text.endswith("\n"), text)
        config = csu.parse_config(text)
        return config["single-compilation-unit"], config["single-compilation-unit-split"]

    def test_entries(self):
        # (SINGLE_COMPILATION_UNIT, SINGLE_COMPILATION_UNIT_CHUNKS, SINGLE_COMPILATION_UNIT_SPLIT) -> the entries, 0 or
        # 1 whatever form of a true or false value the options have; None leaves the variable unset
        for scu, chunks, split, expected in (
                ("1", "1", "ON", ("1", "1")),          # build.sh: the split single compilation unit
                ("ON", "1", "TRUE", ("1", "1")),
                ("1", "1", "OFF", ("1", "0")),         # build-perf.sh, test-macos.sh: one unit, not split
                ("1", "1", None, ("1", "0")),
                ("1", None, "ON", ("1", "1")),         # chunks unset: one unit
                ("1", "4", "ON", ("0", "0")),          # chunked: the split is ignored (CMakeLists.txt warns)
                ("1", "4", "OFF", ("0", "0")),
                ("OFF", "1", "ON", ("0", "0")),        # separate units
                ("0", "1", "OFF", ("0", "0"))):
            variables = {"SINGLE_COMPILATION_UNIT": scu, "SINGLE_COMPILATION_UNIT_CHUNKS": chunks,
                "SINGLE_COMPILATION_UNIT_SPLIT": split}
            variables = {k: v for k, v in variables.items() if v is not None}
            with self.subTest(**variables):
                self.assertEqual(expected, self.entries(**variables))

    def test_entries_check_against_the_budgets(self):
        # the entries of build.sh's build are those that the aarch64 musl budgets are calibrated for, and those of an
        # unsplit build are not
        settings, _ = csu.parse_budgets(csu.select_budgets("aarch64-alpine-linux-musl").read_text())
        _, split = self.entries(SINGLE_COMPILATION_UNIT="1", SINGLE_COMPILATION_UNIT_CHUNKS="1",
            SINGLE_COMPILATION_UNIT_SPLIT="ON")
        self.assertEqual(settings["single-compilation-unit-split"], split)
        _, split = self.entries(SINGLE_COMPILATION_UNIT="1", SINGLE_COMPILATION_UNIT_CHUNKS="1",
            SINGLE_COMPILATION_UNIT_SPLIT="OFF")
        self.assertNotEqual(settings["single-compilation-unit-split"], split)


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
            ([csu.Symbol("K::g(int) [clone .part.0]"), csu.Symbol("XK::f(int) [clone .part.0]"),
                csu.Symbol("K::f(int)")], None),
            ([csu.Symbol("K::f(int) [clone .constprop.0] [clone .isra.0]")], None),
        )
        for symbols, split in cases:
            with build_dir(su) as d:
                b = write_budgets(d, "100 K::f\n")
                # the symbols are not in an object file: their code is a stand-in (see NoCodeOrSymbolTest)
                with unittest.mock.patch.object(csu, "object_symbols", return_value=symbols), \
                        unittest.mock.patch.object(csu, "disassemble", return_value=[("ret", "", None)]):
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
        # another compiler and builds that are not Release builds are skipped; a Release build of the budgets'
        # compiler for another target (C library) fails as MISCALIBRATED
        for compiler, build_type, target in (("Clang", "Release", "x86_64-linux-gnu"),
                ("GNU", "Debug", "x86_64-linux-gnu"), ("GNU", "RelWithDebInfo", "x86_64-linux-gnu"),
                ("GNU", "MinSizeRel", "x86_64-linux-gnu"), ("GNU", "release", "x86_64-alpine-linux-musl")):
            with build_dir(GCC_SU, compiler, build_type, target=target) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n")
                rc, out, _ = run(["--budgets", b, str(d)])
                if target == "x86_64-alpine-linux-musl":
                    self.assertEqual(1, rc, out)
                    self.assertIn("FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are "
                        "not calibrated for this build: target x86_64-alpine-linux-musl", out)
                else:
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
            self.assertIn("the budgets are for GNU 14 (14.1.0), the build's compiler is GNU 15.2.0", out)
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
            self.assertRegex(out, r"OVER\s+UserVariantBase::eval")
        # other flags are not: link-time optimization, hardening flags, another optimization level
        for kwargs, text in (({"cxx_flags": "-fno-strict-aliasing -std=c++20 -flto"}, "cxx-flags"),
                ({"cxx_flags": "-O2 -fstack-protector-strong -fno-strict-aliasing -std=c++20"}, "cxx-flags"),
                ({"build_type_flags": "-O2 -DNDEBUG"}, "build-type-flags"),
                # another distribution's GCC with other hardening defaults (Alpine's), link-time optimization, and a
                # multi-config generator, which has no build type at configure time
                ({"hardening": "_FORTIFY_SOURCE=2 __SSP_STRONG__=3"}, "hardening"),
                ({"ipo": "1"}, "link-time optimization"),
                ({"build_type": "multi-config", "build_type_flags": ""}, "not a Release build (build type "
                "multi-config)")):
            with build_dir(GCC_SU, **kwargs) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n", settings)
                rc, out, _ = run(["--budgets", b, str(d)])
                self.assertIn(text, out)
                # a multi-config generator has no build type at configure time: skipped; the others fail
                if "build_type" in kwargs:
                    self.assertEqual(0, rc, out)
                    self.assertIn("SKIPPED", out)
                else:
                    self.assertEqual(1, rc, out)
                    self.assertIn("FAILED: MISCALIBRATED", out)

    def test_chunked_or_separate_units_build_fails(self):
        # the budgets are for a single compilation unit: a chunked (SINGLE_COMPILATION_UNIT_CHUNKS > 1) or
        # separate-units build fails as MISCALIBRATED, unless --force; a configuration without the entry and an
        # explicit single unit are checked
        for single_unit, checked in (("0", False), ("1", True), (None, True)):
            with build_dir(GCC_SU, single_unit=single_unit) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n")
                rc, out, _ = run(["--budgets", b, str(d)])
                if checked:
                    self.assertEqual(1, rc, out)
                    self.assertNotIn("SKIPPED", out)
                else:
                    self.assertEqual(1, rc, out)
                    self.assertIn("FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are "
                        "not calibrated for this build: libqore is not built as a single compilation unit", out)
                    rc, out, _ = run(["--budgets", b, "--force", str(d)])
                    self.assertEqual(1, rc, out)

    def test_split_single_compilation_unit(self):
        # budgets that record the split of the single compilation unit (SINGLE_COMPILATION_UNIT_SPLIT) check only a
        # build with the same split; another fails as MISCALIBRATED, as does a build whose configuration does not say
        # (written before the entry existed: reconfigure it); --force checks it anyway
        settings = ("@compiler GNU\n@build-type Release\n@compiler-version 15.2.0\n@target x86_64-linux-gnu\n"
            "@single-compilation-unit-split %s\n")
        for budget_split in ("0", "1"):
            for config_split in ("0", "1", None):
                with self.subTest(budgets=budget_split, config=config_split), \
                        build_dir(GCC_SU, split=config_split) as d:
                    b = write_budgets(d, "1 UserVariantBase::eval\n", settings % budget_split)
                    rc, out, _ = run(["--budgets", b, "--skip-exit-code", "77", str(d)])
                    self.assertEqual(1, rc, out)
                    if config_split == budget_split:
                        self.assertRegex(out, r"OVER\s+UserVariantBase::eval")
                        self.assertNotIn("MISCALIBRATED", out)
                        continue
                    self.assertIn("FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are "
                        "not calibrated for this build: single-compilation-unit-split %r, budgets for %r"
                        % (config_split or "", budget_split), out)
                    if config_split is None:
                        self.assertIn("reconfigure", out)
                    self.assertNotIn("OVER", out)
                    rc, out, _ = run(["--budgets", b, "--force", str(d)])
                    self.assertEqual(1, rc, out)
                    self.assertIn("note: the budgets are not calibrated for this build: "
                        "single-compilation-unit-split", out)
                    self.assertRegex(out, r"OVER\s+UserVariantBase::eval")
        # budgets that do not record it check every build, split or not
        for config_split in ("0", "1", None):
            with self.subTest(budgets=None, config=config_split), build_dir(GCC_SU, split=config_split) as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n")
                rc, out, _ = run(["--budgets", b, str(d)])
                self.assertEqual(1, rc, out)
                self.assertRegex(out, r"OVER\s+UserVariantBase::eval")
                self.assertNotIn("MISCALIBRATED", out)
        # the setting is 0 or 1
        for value in ("yes", "2", "on"):
            with self.subTest(value=value), build_dir(GCC_SU, split="1") as d:
                b = write_budgets(d, "1 UserVariantBase::eval\n", settings % value)
                rc, _, err = run(["--budgets", b, str(d)])
                self.assertEqual(2, rc, err)
                self.assertIn("@single-compilation-unit-split %s: 0 or 1" % value, err)

    def test_frames_record_the_split(self):
        # the frames of a skipped build name its split, so that a budget file made from them (--make-budgets) records
        # it; a configuration without the entry gives none
        for config_split in ("0", "1", None):
            with self.subTest(config=config_split), build_dir(GCC_SU, split=config_split) as d:
                lines = csu.frame_lines(csu.parse_config((Path(d) / "stack-usage-config.txt").read_text()), [])
                splits = [line for line in lines if "@single-compilation-unit-split" in line]
                if config_split is None:
                    self.assertEqual([], splits)
                else:
                    self.assertEqual(["stack-usage-frame: @single-compilation-unit-split %s" % config_split], splits)
                    made = csu.make_budgets("\n".join(lines + ["stack-usage-frame: 512 UserVariantBase::eval"]))
                    self.assertEqual(config_split, csu.parse_budgets(made)[0]["single-compilation-unit-split"])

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
            # a configuration of the budgets' compiler and major version (an empty or missing one is an input error)
            (tmp / "stack-usage-config.txt").write_text("compiler=GNU\ncompiler-version=15.2.0\nbuild-type=Release\n"
                "target=x86_64-linux-gnu\n")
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

    def test_symbol_table_without_functions_fails(self):
        # elf_symbols() returning no function (a symbol table that is not understood) fails every budgeted function
        # that has records, instead of passing it unexamined; so does code that is not disassembled
        results = self.check(DYNAMIC_CPP, ["fixed"])
        self.assertIsNone(results["fixed"][5], results["fixed"])
        with unittest.mock.patch.object(csu, "elf_symbols", return_value=[]):
            results = self.check(DYNAMIC_CPP, ["fixed"])
        self.assertEqual("NO-SYMBOL", results["fixed"][5][0] if results["fixed"][5] else None, results["fixed"])
        with unittest.mock.patch.object(csu, "parse_disassembly", return_value=[]):
            results = self.check(DYNAMIC_CPP, ["fixed"])
        self.assertEqual("NO-CODE", results["fixed"][5][0] if results["fixed"][5] else None, results["fixed"])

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



def macho_toolchain():
    """Returns (True, "") if c++ is Apple clang and objdump reads Mach-O object files (llvm-objdump, as on macOS),
    which the Mach-O object code tests need, else (False, the reason)"""
    if platform.system() != "Darwin":
        return False, "not macOS (Mach-O object files)"
    for tool in ("c++", "objdump", "c++filt"):
        if not shutil.which(tool):
            return False, "%s is not available" % tool
    try:
        macros = subprocess.run(["c++", "-dM", "-E", "-x", "c++", os.devnull], stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, universal_newlines=True).stdout
        if "__clang__" not in macros or "__APPLE__" not in macros:
            return False, "c++ is not Apple clang"
    except OSError as e:
        return False, "cannot run the toolchain: %s" % e
    return True, ""


MACHO_TOOLCHAIN = macho_toolchain()

# llvm-objdump's output for a Mach-O object file of Apple clang 21 (arm64), as check-stack-usage.py runs it: the
# symbol table (-t -C; no sizes, "ltmp" labels at the start of each section), the section headers (-h) and the
# disassembly with relocations (-dr -C --no-show-raw-insn -j __text, which demangles neither the relocations nor the
# symbols that they name, with the platform's underscore), of:
#   int K::f(double x) { ... }               # 0x0, 0xb0 bytes
#   int K::f(int x) { ... f((double)x) ... }  # 0xb0, calls K::f(double): OVERLOAD-CALL
#   int K::g(double x) { ... }               # 0x160
#   int K::g(int x) { return g((double)(x + 1)); }  # 0x1f0, a tail call: not an overload call
#   int fw(int x, int y) { return h(x, y); }  # 0x200, only a branch: FOLDED (hidden visibility, as libqore's)
MACHO_SYMBOLS = """
t.cpp.o:\tfile format mach-o arm64

SYMBOL TABLE:
0000000000000000 l     F __TEXT,__text ltmp0
0000000000000208 l     O __LD,__compact_unwind ltmp1
0000000000000000 g     F __TEXT,__text K::f(double)
00000000000000b0 g     F __TEXT,__text K::f(int)
0000000000000160 g     F __TEXT,__text K::g(double)
00000000000001f0 g     F __TEXT,__text K::g(int)
0000000000000200 g     F __TEXT,__text .hidden fw(int, int)
0000000000000000         *UND* h(int, int)
0000000000000000         *UND* use(char*)
"""
# the same without -C: the mangled names, with the platform's underscore
MACHO_SYMBOLS_MANGLED = """
t.cpp.o:\tfile format mach-o arm64

SYMBOL TABLE:
0000000000000000 l     F __TEXT,__text ltmp0
0000000000000208 l     O __LD,__compact_unwind ltmp1
0000000000000000 g     F __TEXT,__text __ZN1K1fEd
00000000000000b0 g     F __TEXT,__text __ZN1K1fEi
0000000000000160 g     F __TEXT,__text __ZN1K1gEd
00000000000001f0 g     F __TEXT,__text __ZN1K1gEi
0000000000000200 g     F __TEXT,__text .hidden __Z2fwii
0000000000000000         *UND* __Z1hii
0000000000000000         *UND* __Z3usePc
"""
MACHO_HEADERS = """
t.cpp.o:\tfile format mach-o arm64

Sections:
Idx Name             Size     VMA              Type
  0 __text           00000204 0000000000000000 TEXT
  1 __compact_unwind 00000060 0000000000000208 DATA
"""
MACHO_DISASSEMBLY = {
    0x0: """
0000000000000000 <ltmp0>:
       0:      \tsub\tsp, sp, #0x200
       4:      \tmov\tx0, sp
       8:      \tbl\t0x8 <ltmp0+0x8>
\t\t0000000000000008:  ARM64_RELOC_BRANCH26\t__Z3usePc
       c:      \tret
""",
    0xb0: """
00000000000000b0 <K::f(int)>:
      b0:      \tsub\tsp, sp, #0x260
      b4:      \tbl\t0xb4 <K::f(int)+0x4>
\t\t00000000000000b4:  ARM64_RELOC_BRANCH26\t__Z3usePc
      b8:      \tscvtf\td0, w19
      bc:      \tbl\t0xbc <K::f(int)+0xc>
\t\t00000000000000bc:  ARM64_RELOC_BRANCH26\t__ZN1K1fEd
      c0:      \tret
""",
    0x160: """
0000000000000160 <K::g(double)>:
     160:      \tsub\tsp, sp, #0x200
     164:      \tbl\t0x164 <K::g(double)+0x4>
\t\t0000000000000164:  ARM64_RELOC_BRANCH26\t__Z3usePc
     168:      \tret
""",
    0x1f0: """
00000000000001f0 <K::g(int)>:
     1f0:      \tadd\tw8, w0, #0x1
     1f4:      \tscvtf\td0, w8
     1f8:      \tb\t0x1f8 <K::g(int)+0x8>
\t\t00000000000001f8:  ARM64_RELOC_BRANCH26\t__ZN1K1gEd
""",
    0x200: """
0000000000000200 <fw(int, int)>:
     200:      \tb\t0x200 <fw(int, int)>
\t\t0000000000000200:  ARM64_RELOC_BRANCH26\t__Z1hii
""",
}
# Apple clang's records: "file:line:mangled name", without the column
MACHO_SU = ("t.cpp:4:_ZN1K1fEd\t544\tstatic\nt.cpp:5:_ZN1K1fEi\t656\tstatic\nt.cpp:6:_ZN1K1gEd\t544\tstatic\n"
    "t.cpp:7:_ZN1K1gEi\t0\tstatic\nt.cpp:8:_Z2fwii\t0\tstatic\n")
MANGLED = {"_ZN1K1fEd": "K::f(double)", "_ZN1K1fEi": "K::f(int)", "_ZN1K1gEd": "K::g(double)",
    "_ZN1K1gEi": "K::g(int)", "_Z2fwii": "fw(int, int)", "_Z3usePc": "use(char*)", "_Z1hii": "h(int, int)"}

# GNU objdump's output for the same functions in an ELF object file of GCC (aarch64): sizes in the symbol table,
# demangled relocations
ELF_SYMBOLS = """
t.cpp.o:     file format elf64-littleaarch64

SYMBOL TABLE:
0000000000000000 l    df *ABS*\t0000000000000000 t.cpp
0000000000000000 g     F .text\t00000000000000b0 K::f(double)
00000000000000b0 g     F .text\t00000000000000b0 K::f(int)
0000000000000160 g     F .text\t0000000000000090 K::g(double)
00000000000001f0 g     F .text\t0000000000000010 K::g(int)
0000000000000200 g     F .text\t0000000000000004 fw(int, int)
0000000000000000         *UND*\t0000000000000000 use(char*)
"""
ELF_DISASSEMBLY = {
    0x0: """
0000000000000000 <K::f(double)>:
   0:\tsub\tsp, sp, #0x200
   4:\tbl\t0 <use(char*)>
\t\t\t4: R_AARCH64_CALL26\tuse(char*)
   8:\tret
""",
    0xb0: """
00000000000000b0 <K::f(int)>:
  b0:\tsub\tsp, sp, #0x260
  b4:\tbl\t0 <use(char*)>
\t\t\tb4: R_AARCH64_CALL26\tuse(char*)
  b8:\tbl\t0 <K::f(double)>
\t\t\tb8: R_AARCH64_CALL26\tK::f(double)
  bc:\tret
""",
    0x160: """
0000000000000160 <K::g(double)>:
 160:\tsub\tsp, sp, #0x200
 164:\tret
""",
    0x1f0: """
00000000000001f0 <K::g(int)>:
 1f0:\tadd\tw8, w0, #0x1
 1f4:\tscvtf\td0, w8
 1f8:\tb\t0 <K::g(double)>
\t\t\t1f8: R_AARCH64_JUMP26\tK::g(double)
""",
    0x200: """
0000000000000200 <fw(int, int)>:
 200:\tb\t0 <h(int, int)>
\t\t\t200: R_AARCH64_JUMP26\th(int, int)
""",
}
ELF_SU = ("t.cpp:4:5:int K::f(double)\t544\tstatic\nt.cpp:5:5:int K::f(int)\t656\tstatic\n"
    "t.cpp:6:5:int K::g(double)\t544\tstatic\nt.cpp:7:5:int K::g(int)\t0\tstatic\n"
    "t.cpp:8:5:int fw(int, int)\t0\tstatic\n")


def fake_objdump(symbols, headers, disassembly, mangled_symbols=None, calls=None):
    """Returns a stand-in for subprocess.run that gives the output of objdump (and of c++filt for the names of
    MANGLED) for the fixtures; the commands are appended to calls"""
    def run(cmd, input=None, **kwargs):
        if calls is not None:
            calls.append(cmd)
        if cmd[0] == "c++filt":
            out = "\n".join(MANGLED.get(n, n) for n in input.splitlines()) + "\n"
        elif "-t" in cmd:
            out = symbols if "-C" in cmd or mangled_symbols is None else mangled_symbols
        elif "-h" in cmd:
            out = headers
        else:
            batch = [a for a in cmd if a.startswith("--disassemble-symbols=")]
            if batch:
                # the functions by their mangled names (Mach-O), with their mangled names
                addresses = {}
                for line in (mangled_symbols or "").splitlines():
                    parts = line.split()
                    if len(parts) >= 5 and parts[2] == "F":
                        addresses[parts[-1]] = int(parts[0], 16)
                demangled = {"_" + k: v for k, v in MANGLED.items()}
                out = ""
                for name in batch[0].split("=", 1)[1].split(","):
                    text = disassembly[addresses[name]]
                    for key, value in demangled.items():
                        text = text.replace("<%s" % value, "<%s" % key)
                    out += text
            else:
                start = int([a for a in cmd if a.startswith("--start-address=")][0].split("=")[1])
                out = disassembly[start]
        return subprocess.CompletedProcess(cmd, 0, out, "")
    return run


class ObjectFormatTest(unittest.TestCase):
    """The check on both object file formats, with the output of llvm-objdump (Mach-O, Apple clang) and GNU objdump
    (ELF, GCC) for the same functions as fixtures: the symbol table, the sizes of Mach-O's functions, relocations and
    the problems found in them"""

    def check(self, su, symbols, headers, disassembly, mangled_symbols=None, calls=None):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "t.cpp.su").write_text(su)
            # the object file must exist; its contents are the fixtures
            (tmp / "t.cpp.o").write_bytes(b"")
            fake = fake_objdump(symbols, headers, disassembly, mangled_symbols, calls)
            with unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake), \
                    unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/tool"):
                frames = csu.collect_frames(tmp)
                return {r[0]: r for r in csu.check([(f, 100000, 1) for f in ("K::f", "K::g", "fw")], frames)}, \
                    frames

    def assert_results(self, results):
        # K::f(int) calls K::f(double): both frames are on the stack
        self.assertEqual("OVERLOAD-CALL", results["K::f"][5][0], results["K::f"])
        self.assertTrue(results["K::f"][5][1].startswith("K::f(int) calls K::f(double)"), results["K::f"])
        # K::g(int) only tail-calls K::g(double), another overload: charged the larger frame, no problem
        self.assertEqual((544, None, None), (results["K::g"][2], results["K::g"][4], results["K::g"][5]))
        # fw only branches to h(): it runs in h's frame
        self.assertEqual("FOLDED", results["fw"][5][0], results["fw"])
        self.assertIn("frame of h(int, int)", results["fw"][5][1])

    def test_macho(self):
        calls = []
        results, frames = self.check(MACHO_SU, MACHO_SYMBOLS, MACHO_HEADERS, MACHO_DISASSEMBLY, MACHO_SYMBOLS_MANGLED,
            calls)
        # the functions of the object file are disassembled with one run of llvm-objdump, by their mangled names
        runs = [c for c in calls if c[0] == "objdump" and "-dr" in c]
        self.assertEqual(1, len(runs), runs)
        self.assertIn("--disassemble-symbols=__Z2fwii,__ZN1K1fEd,__ZN1K1fEi,__ZN1K1gEd,__ZN1K1gEi", runs[0])
        self.assertNotIn("-C", runs[0])
        # Apple clang's records are demangled
        self.assertEqual(["K::f(double)", "K::f(int)", "K::g(double)", "K::g(int)", "fw(int, int)"],
            [f[0] for f in frames])
        self.assertEqual(["t.cpp:4", "t.cpp:5", "t.cpp:6", "t.cpp:7", "t.cpp:8"], [f[3] for f in frames])
        self.assert_results(results)

    def test_elf(self):
        results, _ = self.check(ELF_SU, ELF_SYMBOLS, "", ELF_DISASSEMBLY)
        self.assert_results(results)

    def test_macho_symbols(self):
        # the functions of the symbol table, not the ltmp labels; a function ends where the next symbol of its section
        # starts, the last at the end of the section
        syms = csu.macho_symbols(MACHO_SYMBOLS, MACHO_HEADERS, None, MACHO_SYMBOLS_MANGLED)
        self.assertEqual([("K::f(double)", "__TEXT,__text", 0, 0xb0, "__ZN1K1fEd"),
            ("K::f(int)", "__TEXT,__text", 0xb0, 0xb0, "__ZN1K1fEi"),
            ("K::g(double)", "__TEXT,__text", 0x160, 0x90, "__ZN1K1gEd"),
            ("K::g(int)", "__TEXT,__text", 0x1f0, 0x10, "__ZN1K1gEi"), ("fw(int, int)", "__TEXT,__text", 0x200, 4,
            "__Z2fwii")], [(s.name, s.section, s.address, s.size, s.mangled) for s in syms])
        # without the mangled names (a symbol table of another length), the functions are disassembled one by one
        self.assertEqual([None] * 5, [s.mangled for s in csu.macho_symbols(MACHO_SYMBOLS, MACHO_HEADERS, None, "")])

    def test_elf_symbols(self):
        syms = csu.elf_symbols(ELF_SYMBOLS)
        self.assertEqual([("K::f(double)", ".text", 0, 0xb0), ("K::f(int)", ".text", 0xb0, 0xb0),
            ("K::g(double)", ".text", 0x160, 0x90), ("K::g(int)", ".text", 0x1f0, 0x10),
            ("fw(int, int)", ".text", 0x200, 4)], [(s.name, s.section, s.address, s.size) for s in syms])

    def test_macho_section_and_relocations(self):
        # llvm-objdump is given the section without its segment, and the relocations' mangled names are demangled
        calls = []
        fake = fake_objdump(MACHO_SYMBOLS, MACHO_HEADERS, MACHO_DISASSEMBLY)

        def run(cmd, **kwargs):
            calls.append(cmd)
            return fake(cmd, **kwargs)
        sym = csu.Symbol("K::f(int)", "__TEXT,__text", 0xb0, 0xb0, Path("t.cpp.o"))
        with unittest.mock.patch.object(csu.subprocess, "run", side_effect=run), \
                unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/tool"):
            insns = csu.disassemble(sym, {})
        self.assertIn(["-j", "__text"], [c[i:i + 2] for c in calls for i in range(len(c) - 1)])
        self.assertEqual([("sub", None), ("bl", "use(char*)"), ("scvtf", None), ("bl", "K::f(double)"),
            ("ret", None)], [(i[0], i[2]) for i in insns])

    def test_demangle(self):
        # mangled names with and without the platform's underscore; others are kept
        with unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake_objdump("", "", {})), \
                unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/c++filt"):
            self.assertEqual({"_ZN1K1fEd": "K::f(double)", "__ZN1K1fEi": "K::f(int)", "main": "main"},
                csu.demangle(["_ZN1K1fEd", "__ZN1K1fEi", "main"]))
        # without c++filt, a mangled name is an input error; a name that needs none is not
        with unittest.mock.patch.object(csu.shutil, "which", return_value=None):
            self.assertEqual({"main": "main"}, csu.demangle(["main"]))
            with self.assertRaises(csu.InputError):
                csu.demangle(["_ZN1K1fEd"])

    def test_clang_record_locations(self):
        # Apple clang: "file:line:mangled-name"; GCC: "file:line:column:signature"
        self.assertEqual(("_ZN1K1fEd", 544, "t.cpp:4"), csu.parse_su_line("t.cpp:4:_ZN1K1fEd\t544\tstatic"))
        self.assertEqual(("int A::f(int)", 64, "/s/a.cpp:3:5"),
            csu.parse_su_line("/s/a.cpp:3:5:int A::f(int)\t64\tstatic"))


class NoCodeOrSymbolTest(unittest.TestCase):
    """A budgeted function with frame records but no function in the symbol tables that were read fails as NO-SYMBOL,
    and one whose code is not disassembled as NO-CODE (issue #8725): otherwise the checks of its code (SPLIT, FOLDED,
    OVERLOAD-CALL) pass without examining any, as they did when the symbol table of an object file was not understood
    (the mutant of macho_symbols() that returns no function passed the check of libqore)"""

    FORMATS = {
        "Mach-O": (MACHO_SU, MACHO_SYMBOLS, MACHO_HEADERS, MACHO_DISASSEMBLY, MACHO_SYMBOLS_MANGLED, "macho_symbols"),
        "ELF": (ELF_SU, ELF_SYMBOLS, "", ELF_DISASSEMBLY, None, "elf_symbols"),
    }

    def check(self, su, symbols, headers, disassembly, mangled_symbols=None):
        """Returns the results of K::f, K::g and fw (see ObjectFormatTest.check())"""
        return ObjectFormatTest.check(self, su, symbols, headers, disassembly, mangled_symbols)[0]

    def test_no_function_in_the_symbol_tables(self):
        for label, (su, symbols, headers, disassembly, mangled, reader) in self.FORMATS.items():
            # a symbol table that is read but gives no function (the reviewer's mutant)
            with unittest.mock.patch.object(csu, reader, return_value=[]):
                results = self.check(su, symbols, headers, disassembly, mangled)
            for func in ("K::f", "K::g", "fw"):
                problem = results[func][5]
                self.assertEqual("NO-SYMBOL", problem[0] if problem else None, "%s: %s" % (label, results[func]))
                self.assertIn("%s has frame records but no function in the symbol tables" % func, problem[1])
            # a symbol table of another form, whose functions are not recognized (no "F" flag)
            results = self.check(su, symbols.replace("     F ", "       "), headers, disassembly,
                mangled.replace("     F ", "       ") if mangled else None)
            self.assertEqual(["NO-SYMBOL"] * 3, [results[f][5][0] if results[f][5] else None
                for f in ("K::f", "K::g", "fw")], label)

    def test_no_code(self):
        # K::g(double) disassembles to nothing (another form of the disassembly, an empty function)
        for label, (su, symbols, headers, disassembly, mangled, _) in self.FORMATS.items():
            empty = dict(disassembly)
            empty[0x160] = ""
            results = self.check(su, symbols, headers, empty, mangled)
            problem = results["K::g"][5]
            self.assertEqual("NO-CODE", problem[0] if problem else None, "%s: %s" % (label, results["K::g"]))
            self.assertIn("the code of K::g (K::g(double) in ", problem[1])
            # the other functions keep their results
            self.assertEqual("OVERLOAD-CALL", results["K::f"][5][0], label)
            self.assertEqual("FOLDED", results["fw"][5][0], label)

    def test_records_in_objects_with_and_without_readable_symbol_tables(self):
        # records of a function in two object files: when the symbol table of one cannot be read (None, which
        # --allow-no-symbols allows), the function may be in it, so its absence from the other is no NO-SYMBOL; when
        # both are read and neither has it, it is
        a, b = Path("a.cpp.su"), Path("b.cpp.su")
        frames = frames_of("/src/a.cpp:1:1:int f(int)\t100\tstatic\n", a) + \
            frames_of("/src/b.cpp:2:1:int f(double)\t200\tstatic\n", b)
        other = csu.Symbol("g(int)", ".text", 0, 16, None)
        own = csu.Symbol("f(int)", ".text", 0, 16, None)
        for tables, expected in (({a: [other], b: None}, None), ({a: None, b: [other]}, None),
                # the function's symbol in a.o only (not the last object file), both tables read: no NO-SYMBOL
                ({a: [own], b: [other]}, None), ({a: [other, own], b: []}, None), ({a: [other], b: [own]}, None),
                ({a: None, b: None}, None), ({a: [other], b: [other]}, "NO-SYMBOL"), ({a: [], b: []}, "NO-SYMBOL")):
            with unittest.mock.patch.object(csu, "object_symbols", side_effect=lambda path, cache: tables[path]), \
                    unittest.mock.patch.object(csu, "disassemble", return_value=[("ret", "", None)]):
                result = csu.check([("f", 1000, 1)], frames)[0]
            self.assertEqual(200, result[2], tables)
            self.assertEqual(expected, result[5][0] if result[5] else None, (tables, result))

    def test_check_fails(self):
        # through the command line: the function that passes with its symbols fails without them; without the object
        # file, --allow-no-symbols checks the records only, as before
        for label, (su, symbols, headers, disassembly, mangled, reader) in self.FORMATS.items():
            macho = label == "Mach-O"
            with build_dir(su, compiler="AppleClang" if macho else "GNU", version="21.0.0" if macho else "15.2.0",
                    target="arm64-apple-darwin27.2.0" if macho else "x86_64-linux-gnu") as d:
                b = write_budgets(d, "1000 K::g\n", CalibrationTest.SETTINGS % "21.0.0" if macho else
                    "@compiler GNU\n@build-type Release\n@compiler-version 15.2.0\n@target x86_64-linux-gnu\n")
                su_path = Path(d) / "CMakeFiles" / "libqore.dir" / "lib" / "single-compilation-unit.cpp.su"
                fake = fake_objdump(symbols, headers, disassembly, mangled)
                rc, out, err = run(["--budgets", b, str(d)])
                self.assertEqual(0, rc, out + err)
                self.assertIn("note: the symbol tables", out)
                su_path.with_suffix(".o").write_bytes(b"")
                with unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake), \
                        unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/tool"):
                    rc, out, err = run(["--budgets", b, str(d)], allow_no_symbols=False)
                    self.assertEqual(0, rc, out + err)
                    self.assertIn("OK       K::g", out)
                    with unittest.mock.patch.object(csu, reader, return_value=[]):
                        rc, out, err = run(["--budgets", b, str(d)], allow_no_symbols=False)
                    self.assertEqual(1, rc, out + err)
                    self.assertRegex(out, r"NO-SYMBOL K::g +budget  1000 B: K::g has frame records but no function")
                    self.assertIn("without symbol or code", out)


@unittest.skipUnless(*MACHO_TOOLCHAIN)
class MachOObjectCodeTest(unittest.TestCase):
    """Functions compiled with Apple clang -O3 for macOS (Mach-O, llvm-objdump): the check finds their frames by
    their demangled names, and the problems that apply to Clang (Clang makes no .part clones, so SPLIT does not)"""

    def check(self, source, funcs):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "t.cpp").write_text(source)
            subprocess.run(["c++", "-O3", "-fstack-usage", "-c", "t.cpp", "-o", "t.cpp.o"], cwd=str(tmp), check=True)
            records = {}
            for line in (tmp / "t.cpp.su").read_text().splitlines():
                name, size = line.split("\t")[:2]
                records[name.split(":", 2)[2]] = int(size)
            results = {r[0]: r for r in csu.check([(f, 100000, 1) for f in funcs], csu.collect_frames(tmp))}
            return results, records

    def test_overloads(self):
        results, records = self.check(OVERLOAD_CPP, ["K::f", "K::g"])
        self.assertEqual("OVERLOAD-CALL", results["K::f"][5][0] if results["K::f"][5] else None, results["K::f"])
        # the tail call of K::g(int) reuses its frame: the larger record of the overloads is the frame
        self.assertIsNone(results["K::g"][5], results["K::g"])
        self.assertEqual(max(records["_ZN1K1gEi"], records["_ZN1K1gEd"]), results["K::g"][2])

    def test_dynamic(self):
        results, records = self.check(DYNAMIC_CPP, ["vla", "dyn_alloca", "fixed"])
        self.assertEqual("DYNAMIC", results["vla"][5][0], results["vla"])
        self.assertEqual("DYNAMIC", results["dyn_alloca"][5][0], results["dyn_alloca"])
        self.assertIsNone(results["fixed"][5], results["fixed"])
        self.assertEqual(records["_Z5fixedi"], results["fixed"][2])

    def test_forwarding_function_is_folded(self):
        results, _ = self.check("extern int h(int, int);\nint fw(int x, int y) { return h(x, y); }\n"
            "int other(int x, int y) { return h(x, y) + 1; }\n", ["fw", "other"])
        self.assertEqual("FOLDED", results["fw"][5][0] if results["fw"][5] else None, results["fw"])
        self.assertIn("h(int, int)", results["fw"][5][1])
        self.assertIsNone(results["other"][5], results["other"])

    def test_symbol_table_without_functions_fails(self):
        # the reviewer's mutant on real object code: macho_symbols() returning no function fails every budgeted
        # function that has records, instead of passing it unexamined
        source = "extern int h(int, int);\nint fw(int x, int y) { return h(x, y); }\n" \
            "int other(int x, int y) { return h(x, y) + 1; }\n"
        results, _ = self.check(source, ["fw", "other"])
        self.assertIsNone(results["other"][5], results["other"])
        with unittest.mock.patch.object(csu, "macho_symbols", return_value=[]):
            results, _ = self.check(source, ["fw", "other"])
        for func in ("fw", "other"):
            self.assertEqual("NO-SYMBOL", results[func][5][0] if results[func][5] else None, results[func])

    def test_internal_names(self):
        # functions of an anonymous namespace and static functions, demangled from Clang's records
        results, records = self.check(OVERLOAD_CLONE_CPP + "static int sf(int x) { char b[300]; "
            "memset(b, x, sizeof b); use(b); return b[2]; }\nint (*psf)(int) = sf;\n", ["{anonymous}::K::f", "sf"])
        # the records of its overloads that Clang emitted (K::f(int) can be inlined into entry())
        anonymous = [size for name, size in records.items() if name.startswith("_ZN12_GLOBAL__N_11K1fE")]
        self.assertTrue(anonymous, records)
        self.assertEqual(max(anonymous), results["{anonymous}::K::f"][2])
        self.assertEqual(records["_ZL2sfi"], results["sf"][2])


class CalibrationTest(unittest.TestCase):
    """Budget files per compiler major version, the targets of macOS, and the frames that a SKIPPED build prints,
    from which --make-budgets makes a budget file"""

    SETTINGS = "@compiler AppleClang\n@compiler-version %s\n@build-type Release\n@target arm64-apple-darwin\n"

    def test_darwin_version_is_not_part_of_the_target(self):
        self.assertEqual("arm64-apple-darwin", csu.normalize_target("arm64-apple-darwin27.2.0"))
        self.assertEqual("arm64-apple-darwin", csu.normalize_target("arm64-apple-darwin"))
        self.assertEqual("x86_64-linux-gnu", csu.normalize_target("x86_64-linux-gnu"))
        settings, _ = csu.parse_budgets(self.SETTINGS % "21.0.0" + "100 f\n")
        self.assertIsNone(csu.calibration_mismatch(settings, {"compiler": "AppleClang", "compiler-version":
            "21.0.0.21000401", "build-type": "release", "target": "arm64-apple-darwin24.6.0"}))

    def test_budget_file_of_the_compiler_major_version(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "stack-usage-budgets-arm64-apple-darwin-clang17.txt").write_text(self.SETTINGS % "17.0.0" + "1 f\n")
            (tmp / "stack-usage-budgets-arm64-apple-darwin-clang21.txt").write_text(self.SETTINGS % "21.0.0" + "1 f\n")
            for version, name in (("17.0.0.17000013", "clang17"), ("21.0.0.21000401", "clang21"),
                    # no file for the version: the first of the target, which is reported as not calibrated for it
                    ("22.1.0", "clang17")):
                path = csu.select_budgets("arm64-apple-darwin25.1.0", tmp, "AppleClang", version)
                self.assertEqual("stack-usage-budgets-arm64-apple-darwin-%s.txt" % name, path.name, version)
            self.assertEqual(csu.DEFAULT_BUDGETS, csu.select_budgets("x86_64-apple-darwin25.1.0", tmp, "AppleClang",
                "21.0.0"))

    def test_margin(self):
        # about 5% in steps of 16 bytes, at least 32 bytes; 160 bytes for QoreIRInterpreter::execute
        for frame, expected in ((0, 32), (416, 32), (640, 32), (656, 48), (768, 48), (992, 64), (1600, 80)):
            self.assertEqual(expected, csu.margin("f", frame), frame)
        self.assertEqual(160, csu.margin("QoreIRInterpreter::execute", 3488))

    def test_skipped_build_prints_frames_for_a_budget_file(self):
        su = "/src/lib/x.cpp:1:_Z1fi\t400\tstatic\n/src/lib/x.cpp:2:_Z1gi\t1000\tstatic\n"
        with build_dir(su, compiler="AppleClang", version="17.0.0.17000013", target="arm64-apple-darwin24.6.0",
                hardening="__SSP__=1") as d:
            budgets = write_budgets(d, "100 f\n100 g\n", self.SETTINGS % "21.0.0")
            with unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake_objdump("", "", {})), \
                    unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/c++filt"), \
                    unittest.mock.patch.dict(MANGLED, {"_Z1fi": "f(int)", "_Z1gi": "g(int)"}):
                rc, out, err = run(["--budgets", budgets, str(d)])
            # skipped, with the reason, and the frames of this compiler
            self.assertEqual(0, rc, out + err)
            self.assertIn("stack usage: SKIPPED: UNCALIBRATED-COMPILER: no budgets for this build's compiler and major "
                "version: the budgets are for AppleClang 21 (21.0.0), the build's compiler is AppleClang "
                "17.0.0.17000013", out)
            self.assertIn("--make-budgets <this log> > tools/stack-usage-budgets-arm64-apple-darwin-clang17.txt", out)
            self.assertIn("stack-usage-frame: @compiler-version 17.0.0.17000013\n", out)
            self.assertIn("stack-usage-frame: @target arm64-apple-darwin\n", out)
            self.assertIn("stack-usage-frame: 400 f\nstack-usage-frame: 1000 g\n", out)
            # a CI job's log, whose lines have a prefix of their own
            log = "".join("2026-12-10T12:57:20.585359Z 01O " + line + "\n" for line in out.splitlines())
            made = csu.make_budgets(log)
            settings, made_budgets = csu.parse_budgets(made)
            self.assertEqual(("AppleClang", "17.0.0.17000013", "arm64-apple-darwin", "__SSP__=1"),
                (settings["compiler"], settings["compiler-version"], settings["target"], settings["hardening"]))
            self.assertEqual([("f", 432), ("g", 1064)], [(b[0], b[1]) for b in made_budgets])
            # the build passes the budget file made from its frames
            path = Path(d) / "made.txt"
            path.write_text(made)
            with unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake_objdump("", "", {})), \
                    unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/c++filt"), \
                    unittest.mock.patch.dict(MANGLED, {"_Z1fi": "f(int)", "_Z1gi": "g(int)"}):
                rc, out, err = run(["--budgets", str(path), str(d)])
            self.assertEqual(0, rc, out + err)
            self.assertIn("stack usage: OK: 2 function(s) within budget", out)
            self.assertNotIn("stack-usage-frame: ", out)

    def test_frames_option_and_calibrated_build(self):
        with build_dir(CLANG_SU, compiler="AppleClang", version="21.0.0", target="arm64-apple-darwin27.2.0") as d:
            budgets = write_budgets(d, "600 UserVariantBase::eval\n", self.SETTINGS % "21.0.0")
            rc, out, _ = run(["--budgets", budgets, "--frames", str(d)])
            self.assertEqual(0, rc, out)
            self.assertIn("stack-usage-frame: 512 UserVariantBase::eval\n", out)
            self.assertIn("OK       UserVariantBase::eval", out)

    def test_skip_exit_code_and_unprintable_frames(self):
        # a skipped build exits with --skip-exit-code (CI's suites take 77 as skipped); without object files, which
        # the frames need, it is skipped all the same, with a note, as before the frames were printed
        su = "/src/lib/x.cpp:1:5:int f(int)\t400\tstatic\n"
        with build_dir(su, compiler="AppleClang", version="17.0.0", target="arm64-apple-darwin24.6.0") as d:
            budgets = write_budgets(d, "100 f\n", self.SETTINGS % "21.0.0")
            rc, out, _ = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)])
            self.assertEqual(77, rc, out)
            self.assertIn("stack-usage-frame: 400 f\n", out)
            rc, out, err = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)], allow_no_symbols=False)
            self.assertEqual(77, rc, out + err)
            self.assertIn("SKIPPED", out)
            self.assertIn("the frames of this build are not printed", out)
            self.assertNotIn("stack-usage-frame: 400", out)
        with build_dir(su, build_type="Debug") as d:
            rc, out, _ = run(["--skip-exit-code", "77", str(d)])
            self.assertEqual(77, rc, out)
            self.assertIn("SKIPPED: not a Release build", out)
        # a calibrated build that passes exits with 0, one over its budget with 1, and an input error with 2, whatever
        # the skip status
        with build_dir(CLANG_SU, compiler="AppleClang", version="21.0.0", target="arm64-apple-darwin27.2.0") as d:
            budgets = write_budgets(d, "600 UserVariantBase::eval\n", self.SETTINGS % "21.0.0")
            rc, out, _ = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)])
            self.assertEqual(0, rc, out)
            over = write_budgets(d, "100 UserVariantBase::eval\n", self.SETTINGS % "21.0.0")
            rc, out, _ = run(["--budgets", over, "--skip-exit-code", "77", str(d)])
            self.assertEqual(1, rc, out)
            self.assertIn("OVER", out)
            rc, _, err = run(["--budgets", str(Path(d) / "no-such-file.txt"), "--skip-exit-code", "77", str(d)])
            self.assertEqual(2, rc, err)
        # the skip status cannot be that of a failed check or an input error
        for bad in ("1", "2", "256", "-1", "x"):
            with contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit, msg=bad):
                    csu.main(["--skip-exit-code", bad, "."])
        for good in ("0", "3", "77", "255"):
            self.assertEqual(int(good), csu.skip_exit_code(good))

    # the settings of a budget file of Apple clang 21 with every setting that the frames of a build give
    FULL_SETTINGS = ("@compiler AppleClang\n@compiler-version 21.0.0.21000401\n@build-type Release\n"
        "@build-type-flags -O3 -DNDEBUG\n@cxx-flags -fno-strict-aliasing -std=c++20\n@hardening __SSP__=1\n@ipo 0\n"
        "@target arm64-apple-darwin\n")
    # the build that they are calibrated for (build_dir()'s arguments)
    CALIBRATED = {"compiler": "AppleClang", "version": "21.0.0.21000401", "target": "arm64-apple-darwin27.2.0",
        "hardening": "__SSP__=1"}

    def test_miscalibrated_build_fails(self):
        # a Release build of the budgets' compiler and major version that differs from them in anything else fails as
        # MISCALIBRATED, with its frames, whatever the skip status: a change of the build must not turn the check off
        cases = (({"cxx_flags": "-fno-strict-aliasing -std=c++20 -fno-omit-frame-pointer"}, "cxx-flags"),
            ({"build_type_flags": "-O2 -DNDEBUG"}, "build-type-flags"),
            ({"hardening": "__SSP__=1 _FORTIFY_SOURCE=2"}, "hardening"),
            ({"ipo": "1"}, "link-time optimization"),
            ({"target": "x86_64-apple-darwin27.2.0"}, "target x86_64-apple-darwin27.2.0"),
            ({"single_unit": "0"}, "not built as a single compilation unit"),
            # another minor version of the same major version, with other flags
            ({"version": "21.1.0", "ipo": "1"}, "link-time optimization"))
        for change, text in cases:
            with build_dir(CLANG_SU, **dict(self.CALIBRATED, **change)) as d:
                budgets = write_budgets(d, "600 UserVariantBase::eval\n", self.FULL_SETTINGS)
                rc, out, err = run(["--budgets", budgets, str(d)])
                self.assertEqual(1, rc, "%s: %s" % (change, out + err))
                self.assertIn("FAILED: MISCALIBRATED", out)
                rc, out, err = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)])
                self.assertEqual(1, rc, "%s: %s" % (change, out + err))
                self.assertIn("stack usage: FAILED: MISCALIBRATED: the budgets of this build's compiler and major "
                    "version are not calibrated for this build: ", out)
                self.assertIn(text, out)
                self.assertNotIn("SKIPPED", out)
                # the frames, for a budget file if the change is intended
                self.assertIn("stack-usage-frame: 512 UserVariantBase::eval\n", out)
                # without the object files, which the frames need, it fails all the same
                rc, out, err = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)],
                    allow_no_symbols=False)
                self.assertEqual(1, rc, out + err)
                self.assertIn("FAILED: MISCALIBRATED", out)
                self.assertIn("the frames of this build are not printed", out)
                # --force checks the budgets
                rc, out, err = run(["--budgets", budgets, "--force", str(d)])
                self.assertEqual(0, rc, out + err)
                self.assertIn("OK: 1 function(s) within budget", out)
        # the calibrated build passes
        with build_dir(CLANG_SU, **self.CALIBRATED) as d:
            budgets = write_budgets(d, "600 UserVariantBase::eval\n", self.FULL_SETTINGS)
            rc, out, err = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)])
            self.assertEqual(0, rc, out + err)
            self.assertIn("OK: 1 function(s) within budget", out)

    def test_compiler_without_budgets_is_skipped(self):
        # only a compiler and major version without budgets, and a build that is not a Release build, are skipped, as
        # no budget file is for them
        for change, text in (({"version": "17.0.0.17000013"}, "UNCALIBRATED-COMPILER: no budgets for this build's "
                "compiler and major version: the budgets are for AppleClang 21 (21.0.0.21000401), the build's "
                "compiler is AppleClang 17.0.0.17000013"),
                ({"version": "17.0.0.17000013", "cxx_flags": "-fno-omit-frame-pointer"}, "UNCALIBRATED-COMPILER"),
                ({"compiler": "Clang"}, "UNCALIBRATED-COMPILER: no budgets for this build's compiler and major "
                "version: compiler Clang, budgets for AppleClang"),
                ({"build_type": "Debug"}, "SKIPPED: not a Release build")):
            with build_dir(CLANG_SU, **dict(self.CALIBRATED, **change)) as d:
                budgets = write_budgets(d, "600 UserVariantBase::eval\n", self.FULL_SETTINGS)
                rc, out, err = run(["--budgets", budgets, "--skip-exit-code", "77", str(d)])
                self.assertEqual(77, rc, "%s: %s" % (change, out + err))
                self.assertIn(text, out)
                self.assertNotIn("MISCALIBRATED", out)
                rc, out, err = run(["--budgets", budgets, str(d)])
                self.assertEqual(0, rc, "%s: %s" % (change, out + err))
                self.assertIn("SKIPPED", out)

    def test_repository_budgets_of_apple_clang_are_strict(self):
        # the reviewer's run with the budget file of the repository, chosen by the build's target and compiler: the
        # calibrated build passes, one with -fno-omit-frame-pointer fails, one of an Apple clang without a budget file
        # (16) is skipped
        path = ROOT / "tools" / "stack-usage-budgets-arm64-apple-darwin-clang21.txt"
        settings, budgets = csu.parse_budgets(path.read_text(), str(path))
        su = "".join("/src/lib/x.cpp:%d:%s\t%d\tstatic\n" % (i, func, budget - 16)
            for i, (func, budget, _) in enumerate(budgets, 1))
        build = {"compiler": settings["compiler"], "version": settings["compiler-version"],
            "target": settings["target"] + "27.2.0", "build_type_flags": settings["build-type-flags"],
            "cxx_flags": settings["cxx-flags"], "hardening": settings["hardening"], "ipo": settings["ipo"],
            "split": settings["single-compilation-unit-split"]}
        for change, rc_expected, text in (({}, 0, "OK: %d function(s) within budget" % len(budgets)),
                ({"cxx_flags": settings["cxx-flags"] + " -fno-omit-frame-pointer"}, 1, "FAILED: MISCALIBRATED"),
                ({"split": "1"}, 1, "FAILED: MISCALIBRATED"),
                ({"version": "16.0.0.16000026"}, 77, "SKIPPED: UNCALIBRATED-COMPILER")):
            with build_dir(su, **dict(build, **change)) as d:
                rc, out, err = run(["--skip-exit-code", "77", str(d)])
                self.assertEqual(rc_expected, rc, "%s: %s" % (change, out + err))
                self.assertIn(text, out)

    # the frames that the test-macos job 281534 (pipeline 77936, AppleClang 17.0.0.17000013, arm64) printed when it
    # was skipped without a budget file of its compiler, from which stack-usage-budgets-arm64-apple-darwin-clang17.txt
    # was made with --make-budgets
    APPLE_CLANG17_LOG = """stack-usage-frame: @compiler AppleClang
stack-usage-frame: @compiler-version 17.0.0.17000013
stack-usage-frame: @build-type release
stack-usage-frame: @build-type-flags -O3 -DNDEBUG
stack-usage-frame: @cxx-flags -fno-strict-aliasing -std=c++20
stack-usage-frame: @hardening __SSP__=1
stack-usage-frame: @ipo 0
stack-usage-frame: @target arm64-apple-darwin
stack-usage-frame: 3744 QoreIRInterpreter::execute
stack-usage-frame: 736 tryExecuteInterpreterInlineIRFunction
stack-usage-frame: 720 tryExecuteInterpreterInlineIRStaticMethod
stack-usage-frame: 48 evalAndRef
stack-usage-frame: 64 AbstractQoreNode::eval
stack-usage-frame: 192 AbstractMethodCallNode::exec
stack-usage-frame: 192 AbstractMethodCallNode::execByNameTmpArgsDispatchEntry
stack-usage-frame: 864 NormalMethodFunction::evalMethodTmpArgs
stack-usage-frame: 864 StaticMethodFunction::evalMethodTmpArgs
stack-usage-frame: 880 qore_method_private::evalNormalVariant
stack-usage-frame: 16 UserMethodVariant::evalMethod
stack-usage-frame: 384 UserVariantBase::eval
stack-usage-frame: 448 UserClosureVariant::evalClosure
stack-usage-frame: 320 UserVariantBase::evalTiered
stack-usage-frame: 144 UserVariantBase::evalIntern
stack-usage-frame: 960 QoreFunction::evalFunction
stack-usage-frame: 944 QoreFunction::evalFunctionTmpArgs
stack-usage-frame: 0 UserFunctionVariant::evalFunction
stack-usage-frame: 80 FunctionCallNode::evalImpl
stack-usage-frame: 144 StaticMethodCallNode::evalImpl
stack-usage-frame: 96 StatementBlock::execIntern
stack-usage-frame: 80 StatementBlock::execImpl
stack-usage-frame: 304 AbstractStatement::exec
stack-usage-frame: 112 ReturnStatement::execImpl
"""

    def test_repository_budgets_of_apple_clang_17(self):
        # the budget file of Apple clang 17 is the one --make-budgets makes from the job's frames (settings and
        # budgets), names the functions of the clang21 file, is chosen for the job's build, which passes it strictly
        # with those frames; another flag fails as MISCALIBRATED
        path = ROOT / "tools" / "stack-usage-budgets-arm64-apple-darwin-clang17.txt"
        settings, budgets = csu.parse_budgets(path.read_text(), str(path))
        made_settings, made_budgets = csu.parse_budgets(csu.make_budgets(self.APPLE_CLANG17_LOG))
        # the job's log predates the single-compilation-unit-split entry, which the file records as test-macos.sh
        # configures the build (not split; test_budget_files_record_the_split_of_their_builds)
        self.assertEqual("0", settings.pop("single-compilation-unit-split"))
        self.assertEqual(made_settings, settings)
        self.assertEqual([b[:2] for b in made_budgets], [b[:2] for b in budgets])
        _, clang21 = csu.parse_budgets((ROOT / "tools" / "stack-usage-budgets-arm64-apple-darwin-clang21.txt")
            .read_text())
        self.assertEqual([b[0] for b in clang21], [b[0] for b in budgets])
        frames = {line.split()[2]: int(line.split()[1]) for line in self.APPLE_CLANG17_LOG.splitlines()
            if not line.startswith("stack-usage-frame: @")}
        self.assertEqual(sorted(frames), sorted(b[0] for b in budgets))
        build = {"compiler": "AppleClang", "version": "17.0.0.17000013", "build_type": "release",
            "target": "arm64-apple-darwin24.6.0", "build_type_flags": "-O3 -DNDEBUG",
            "cxx_flags": "-fno-strict-aliasing -std=c++20", "hardening": "__SSP__=1", "ipo": "0", "single_unit": "1",
            "split": "0"}
        self.assertEqual(path, csu.select_budgets(build["target"], compiler="AppleClang", version=build["version"]))
        su = "".join("/src/lib/x.cpp:%d:%s\t%d\tstatic\n" % (i, func, size)
            for i, (func, size) in enumerate(sorted(frames.items()), 1))
        for change, rc_expected, text in (({}, 0, "stack usage: OK: 24 function(s) within budget"),
                ({"cxx_flags": "-fno-strict-aliasing -std=c++20 -fno-omit-frame-pointer"}, 1,
                    "FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are not calibrated "
                    "for this build: cxx-flags"),
                ({"hardening": "__SSP_STRONG__=2"}, 1, "FAILED: MISCALIBRATED"),
                ({"single_unit": "0"}, 1, "FAILED: MISCALIBRATED"),
                ({"split": "1"}, 1, "FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are "
                    "not calibrated for this build: single-compilation-unit-split '1', budgets for '0'")):
            with build_dir(su, **dict(build, **change)) as d:
                rc, out, err = run(["--skip-exit-code", "77", str(d)])
                self.assertEqual(rc_expected, rc, "%s: %s" % (change, out + err))
                self.assertIn(text, out)
                self.assertIn("budgets calibrated for AppleClang, release build for arm64-apple-darwin", out)
                self.assertNotIn("SKIPPED", out)
        # the largest frame 161 bytes larger than the job's exceeds its margin of 160 bytes by 1
        frames["QoreIRInterpreter::execute"] += 161
        su = "".join("/src/lib/x.cpp:%d:%s\t%d\tstatic\n" % (i, func, size)
            for i, (func, size) in enumerate(sorted(frames.items()), 1))
        with build_dir(su, **build) as d:
            rc, out, err = run(["--skip-exit-code", "77", str(d)])
            self.assertEqual(1, rc, out + err)
            self.assertRegex(out, r"OVER\s+QoreIRInterpreter::execute\s+3905 B\s+budget\s+3904 B\s+\(\+1\)")

    def test_target_without_budget_file_is_skipped(self):
        # a Release build of a target that has no budget file (riscv64, macOS on x86_64) is UNCALIBRATED-TARGET:
        # skipped with its frames, whatever its compiler and flags, and not checked against the default file of
        # another target; a target with a budget file is checked strictly (MISCALIBRATED below)
        self.assertEqual([], csu.target_budgets("riscv64-linux-gnu"))
        self.assertEqual([], csu.target_budgets("x86_64-apple-darwin24.6.0"))
        for build in ({"target": "riscv64-linux-gnu"},
                {"target": "riscv64-linux-gnu", "cxx_flags": "-fno-strict-aliasing -std=c++20 -fno-omit-frame-pointer",
                    "hardening": "__SSP_STRONG__=3"},
                {"target": "x86_64-apple-darwin24.6.0", "compiler": "AppleClang", "version": "21.0.0.21000401",
                    "hardening": "__SSP__=1"}):
            with build_dir(GCC_SU, **build) as d:
                rc, out, err = run(["--skip-exit-code", "77", str(d)])
                self.assertEqual(77, rc, "%s: %s" % (build, out + err))
                self.assertIn("stack usage: SKIPPED: UNCALIBRATED-TARGET: no budget file for the build's target %s "
                    "(the default budgets, %s, are for x86_64-linux-gnu" % (build["target"], csu.DEFAULT_BUDGETS), out)
                self.assertNotIn("MISCALIBRATED", out)
                self.assertNotIn("UNCALIBRATED-COMPILER", out)
                self.assertIn("stack-usage-frame: @target %s\n" % csu.normalize_target(build["target"]), out)
                rc, out, err = run([str(d)])
                self.assertEqual(0, rc, out + err)
                self.assertIn("UNCALIBRATED-TARGET", out)
                # --force checks the default budgets
                rc, out, err = run(["--force", str(d)])
                self.assertEqual(1, rc, out + err)
                self.assertIn("note: the budgets are not calibrated for this build: ", out)
                self.assertIn("MISSING", out)
        # a budget file given with --budgets is the build's: another target fails
        with build_dir(GCC_SU, target="riscv64-linux-gnu") as d:
            rc, out, err = run(["--budgets", str(csu.DEFAULT_BUDGETS), "--skip-exit-code", "77", str(d)])
            self.assertEqual(1, rc, out + err)
            self.assertIn("FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are not "
                "calibrated for this build: target riscv64-linux-gnu, budgets for x86_64-linux-gnu", out)

    def test_empty_or_missing_target_is_an_input_error(self):
        # a configuration whose -dumpmachine failed (CMake runs it with ERROR_QUIET) has an empty target, which would
        # match no budget file and skip an otherwise calibrated build as UNCALIBRATED-TARGET: an input error instead,
        # also with --budgets
        for target in ("", None):
            with build_dir(GCC_SU, target=target or "") as d:
                config = Path(d) / "stack-usage-config.txt"
                if target is None:
                    config.write_text("".join(line + "\n" for line in config.read_text().splitlines()
                        if not line.startswith("target=")))
                for argv in (["--skip-exit-code", "77", str(d)], ["--budgets", str(csu.DEFAULT_BUDGETS), str(d)]):
                    rc, out, err = run(argv)
                    self.assertEqual(2, rc, "%r %s: %s" % (target, argv, out + err))
                    self.assertIn("stack usage: ERROR: %s has no target (the compiler's -dumpmachine triple" % config,
                        err)
                    self.assertNotIn("SKIPPED", out)
        # the same configuration with its target is checked (and passes the default budgets' settings)
        with build_dir(GCC_SU) as d:
            rc, out, err = run(["--skip-exit-code", "77", str(d)])
            self.assertEqual(1, rc, out + err)
            self.assertIn("MISSING", out)
            self.assertNotIn("SKIPPED", out)

    def test_empty_or_missing_compiler_is_an_input_error(self):
        # an empty or missing compiler or compiler version would match no budget file of the compiler and skip an
        # otherwise calibrated build as UNCALIBRATED-COMPILER: an input error instead, also with --budgets
        for key in ("compiler", "compiler-version"):
            for value in ("", None):
                with build_dir(GCC_SU) as d:
                    config = Path(d) / "stack-usage-config.txt"
                    config.write_text("".join(("%s=%s\n" % (key, value) if value is not None else "")
                        if line.startswith(key + "=") else line + "\n" for line in config.read_text().splitlines()))
                    for argv in (["--skip-exit-code", "77", str(d)],
                            ["--budgets", str(csu.DEFAULT_BUDGETS), "--skip-exit-code", "77", str(d)]):
                        rc, out, err = run(argv)
                        self.assertEqual(2, rc, "%s=%r %s: %s" % (key, value, argv, out + err))
                        self.assertIn("stack usage: ERROR: %s has no %s" % (config, key), err)
                        self.assertNotIn("SKIPPED", out)

    def test_corrupt_budget_file_is_an_input_error(self):
        # a budget file that cannot be parsed or read may be the one of the build's target, whose build would
        # otherwise be skipped as UNCALIBRATED-TARGET: an input error
        settings = ("@compiler GNU\n@compiler-version 15.2.0\n@build-type Release\n@target riscv64-linux-gnu\n")
        for name, corrupt in (("missing target", settings.replace("@target riscv64-linux-gnu\n", "") + "100 f\n"),
                ("bad line", settings + "100 f g\n"), ("Debug budgets", settings.replace("Release", "Debug")),
                ("unreadable", None)):
            with tempfile.TemporaryDirectory() as tools, build_dir(GCC_SU, target="riscv64-linux-gnu") as d, \
                    unittest.mock.patch.object(csu, "DEFAULT_BUDGETS", Path(tools) / "stack-usage-budgets.txt"):
                (Path(tools) / "stack-usage-budgets.txt").write_text(BUDGETS.read_text())
                path = Path(tools) / "stack-usage-budgets-riscv64-linux-gnu.txt"
                if corrupt is None:
                    path.mkdir()
                else:
                    path.write_text(corrupt)
                with self.assertRaises(csu.InputError, msg=name) as e:
                    csu.target_budgets("riscv64-linux-gnu")
                self.assertIn(str(path), str(e.exception), name)
                rc, out, err = run(["--skip-exit-code", "77", str(d)])
                self.assertEqual(2, rc, "%s: %s" % (name, out + err))
                self.assertIn("stack usage: ERROR: ", err)
                self.assertIn(str(path), err)
                self.assertNotIn("SKIPPED", out)
                # without the corrupt file, the target has none: skipped
                if corrupt is None:
                    path.rmdir()
                else:
                    path.unlink()
                rc, out, err = run(["--skip-exit-code", "77", str(d)])
                self.assertEqual(77, rc, "%s: %s" % (name, out + err))
                self.assertIn("UNCALIBRATED-TARGET", out)

    def test_target_with_budget_file_is_strict(self):
        # GNU 15 Release builds of the targets with budget files (chosen by the build's target): other flags fail as
        # MISCALIBRATED, another major version of GCC is skipped (UNCALIBRATED-COMPILER)
        hardening = dict(ARM64_HARDENING, **{"x86_64-linux-gnu": "_FORTIFY_SOURCE=3 __CET__=3 __SSP_STRONG__=3"})
        for target in ("x86_64-linux-gnu", "aarch64-linux-gnu", "aarch64-alpine-linux-musl"):
            for change, rc_expected, text in (
                    ({"cxx_flags": "-fno-strict-aliasing -std=c++20 -fno-omit-frame-pointer"}, 1,
                        "FAILED: MISCALIBRATED: the budgets of this build's compiler and major version are not "
                        "calibrated for this build: cxx-flags"),
                    ({"build_type_flags": "-O2 -DNDEBUG"}, 1, "FAILED: MISCALIBRATED"),
                    ({"hardening": "__SSP_STRONG__=3"}, 1, "FAILED: MISCALIBRATED"),
                    ({"single_unit": "0"}, 1, "FAILED: MISCALIBRATED"),
                    ({"version": "16.1.0"}, 77, "SKIPPED: UNCALIBRATED-COMPILER")):
                with build_dir(GCC_SU, **dict({"target": target, "hardening": hardening[target]}, **change)) as d:
                    rc, out, err = run(["--skip-exit-code", "77", str(d)])
                    self.assertEqual(rc_expected, rc, "%s %s: %s" % (target, change, out + err))
                    self.assertIn(text, out)
                    self.assertIn("budgets calibrated for GNU, Release build for %s" % target, out)
                    self.assertNotIn("UNCALIBRATED-TARGET", out)

    def test_made_budgets_of_a_new_compiler_pass(self):
        # the bootstrap of a new compiler major version (Apple clang 17): its build is skipped with its frames, the
        # budget file that --make-budgets makes from the log is chosen for it and passes, and a later change of its
        # flags fails
        su = "/src/lib/x.cpp:1:_Z1fi\t400\tstatic\n/src/lib/x.cpp:2:_Z1gi\t1000\tstatic\n"
        build = dict(self.CALIBRATED, version="17.0.0.17000013", target="arm64-apple-darwin24.6.0")
        with tempfile.TemporaryDirectory() as tools, build_dir(su, **build) as d, \
                unittest.mock.patch.object(csu, "DEFAULT_BUDGETS", Path(tools) / "stack-usage-budgets.txt"), \
                unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake_objdump("", "", {})), \
                unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/c++filt"), \
                unittest.mock.patch.dict(MANGLED, {"_Z1fi": "f(int)", "_Z1gi": "g(int)"}):
            (Path(tools) / "stack-usage-budgets-arm64-apple-darwin-clang21.txt").write_text(
                self.FULL_SETTINGS + "100 f\n100 g\n")
            argv = ["--skip-exit-code", "77", str(d)]
            rc, out, err = run(argv)
            self.assertEqual(77, rc, out + err)
            self.assertIn("SKIPPED: UNCALIBRATED-COMPILER", out)
            made = Path(tools) / "stack-usage-budgets-arm64-apple-darwin-clang17.txt"
            made_text = csu.make_budgets(out)
            made.write_text(made_text)
            self.assertEqual(made, csu.select_budgets(build["target"], compiler="AppleClang", version=build["version"]))
            rc, out, err = run(argv)
            self.assertEqual(0, rc, out + err)
            self.assertIn("stack usage: OK: 2 function(s) within budget", out)
        with tempfile.TemporaryDirectory() as tools, \
                build_dir(su, **dict(build, cxx_flags="-fno-strict-aliasing -std=c++20 -fno-omit-frame-pointer")) \
                as d, unittest.mock.patch.object(csu, "DEFAULT_BUDGETS", Path(tools) / "stack-usage-budgets.txt"), \
                unittest.mock.patch.object(csu.subprocess, "run", side_effect=fake_objdump("", "", {})), \
                unittest.mock.patch.object(csu.shutil, "which", return_value="/usr/bin/c++filt"), \
                unittest.mock.patch.dict(MANGLED, {"_Z1fi": "f(int)", "_Z1gi": "g(int)"}):
            (Path(tools) / made.name).write_text(made_text)
            self.assertIn("@cxx-flags -fno-strict-aliasing -std=c++20\n", made_text)
            rc, out, err = run(["--skip-exit-code", "77", str(d)])
            self.assertEqual(1, rc, out + err)
            self.assertIn("FAILED: MISCALIBRATED", out)
            self.assertIn(made.name, out)

    def test_make_budgets_duplicate_blocks(self):
        block = ("stack-usage-frame: @compiler AppleClang\nstack-usage-frame: @build-type Release\n"
            "stack-usage-frame: @target arm64-apple-darwin\nstack-usage-frame: 400 f\n")
        # the same block twice is taken once
        settings, budgets = csu.parse_budgets(csu.make_budgets(block + "other log line\n" + block))
        self.assertEqual([("f", 432)], [(b[0], b[1]) for b in budgets])
        # different blocks are refused, counted once each
        with self.assertRaisesRegex(csu.InputError, "2 different frame blocks"):
            csu.make_budgets(block + block.replace("400 f", "500 f") + block)

    def test_make_budgets_errors(self):
        with self.assertRaises(csu.InputError):
            csu.make_budgets("no frames here\n")
        with self.assertRaises(csu.InputError):
            csu.make_budgets("stack-usage-frame: @compiler AppleClang\nstack-usage-frame: @build-type Release\n"
                "stack-usage-frame: @target arm64-apple-darwin\nstack-usage-frame: # MISSING f\n")
        # the command line: a log without frames is an input error
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "job.log"
            log.write_text("nothing\n")
            rc, _, err = run(["--make-budgets", str(log)], allow_no_symbols=False)
            self.assertEqual(2, rc)
            self.assertIn("no \"stack-usage-frame:\" lines found", err)


if __name__ == "__main__":
    unittest.main()
