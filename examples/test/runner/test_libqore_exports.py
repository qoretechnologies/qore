# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Tests of tools/check-libqore-exports.py: libqore exports no debug hook except the ones in
libqore-exported-debug-hooks.txt (qore#8546)

The export lists of ELF and Mach-O libraries are read from stand-in nm output; a library compiled here with the C
compiler (skipped without one) shows that a hidden hook is not reported and an exported one is, with the nm of the
platform; and the libqore of the build in QORE_TEST_BUILD_DIR, or in build/ in this tree, is checked (skipped without
one).
"""

import contextlib
import importlib.util
import io
import os
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRIPT = os.path.join(ROOT, "tools", "check-libqore-exports.py")
BUILD_DIR = os.environ.get("QORE_TEST_BUILD_DIR", os.path.join(ROOT, "build"))


def load_checker():
    spec = importlib.util.spec_from_file_location("check_libqore_exports", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


checker = load_checker()


def build_library():
    """Returns the libqore of the build, or None"""
    try:
        return checker.find_library(BUILD_DIR)
    except ValueError:
        return None


# nm -D --defined-only output of an ELF library
ELF_NM = """\
0000000000012340 T qore_dbg_exported_hook
0000000000012350 T _Z21qore_dbg_cxx_functionv
0000000000412340 B qore_dbg_atomic
0000000000412348 B _ZN18qore_class_private17dbg_class_releaseE
0000000000012360 T qore_rt_dbg_step@@QORE_1
0000000000012370 T _Z8not_hookv
0000000000012380 T my_dbg_function
"""

# nm -gU output of a Mach-O library
MACHO_NM = """\
0000000000012340 T _qore_dbg_exported_hook
0000000000012350 T __Z21qore_dbg_cxx_functionv
0000000000412340 S _qore_dbg_atomic
0000000000412348 S __ZN18qore_class_private17dbg_class_releaseE
0000000000012360 T _qore_rt_dbg_step
0000000000012370 T __Z8not_hookv
0000000000012380 T _my_dbg_function
"""

EXPECTED_NAMES = ["qore_dbg_exported_hook", "_Z21qore_dbg_cxx_functionv", "qore_dbg_atomic",
                  "_ZN18qore_class_private17dbg_class_releaseE", "qore_rt_dbg_step", "_Z8not_hookv", "my_dbg_function"]


class ExportListTest(unittest.TestCase):
    """the export lists of both formats are read the same way"""

    def test_nm_commands(self):
        self.assertEqual(["nm", "-D", "--defined-only", "lib"], checker.nm_command("elf", "lib"))
        self.assertEqual(["nm", "-gU", "lib"], checker.nm_command("macho", "lib"))

    def test_elf(self):
        self.assertEqual(EXPECTED_NAMES, checker.parse_nm(ELF_NM, "elf"))

    def test_macho(self):
        # the underscore that Mach-O prefixes to every name is removed
        self.assertEqual(EXPECTED_NAMES, checker.parse_nm(MACHO_NM, "macho"))

    def test_undefined_symbols_are_skipped(self):
        self.assertEqual([], checker.parse_nm("                 U qore_dbg_imported\n"
                                              "                 w qore_dbg_weak_undefined\n", "elf"))

    def test_qualified_names(self):
        self.assertEqual("qore_dbg_f", checker.qualified_name("qore_dbg_f(int, char const*)"))
        self.assertEqual("ns::C::dbg_m", checker.qualified_name("ns::C::dbg_m(std::vector<int, std::allocator<int> >)"))
        self.assertEqual("ns::dbg_t", checker.qualified_name("std::atomic<bool>* ns::dbg_t<int>(int)"))
        self.assertEqual("qore_class_private::dbg_class_release",
                         checker.qualified_name("qore_class_private::dbg_class_release"))

    def test_hook_names(self):
        for name in ("qore_dbg_x", "qore_rt_dbg_x", "dbg_x", "C::dbg_x", "ns::qore_dbg_x"):
            self.assertTrue(checker.is_hook(name), name)
        for name in ("my_dbg_x", "qore_debug_x", "dbg::x", "debug_x"):
            self.assertFalse(checker.is_hook(name), name)

    @unittest.skipUnless(shutil.which("c++filt"), "no c++filt")
    def test_demangled_hooks(self):
        names = checker.demangle(checker.parse_nm(ELF_NM, "elf"))
        hooks = sorted({q for q in map(checker.qualified_name, names) if checker.is_hook(q)})
        self.assertEqual(["qore_class_private::dbg_class_release", "qore_dbg_atomic", "qore_dbg_cxx_function",
                          "qore_dbg_exported_hook", "qore_rt_dbg_step"], hooks)


def stripping_cxxfilt(tmp):
    """Writes a c++filt to tmp that runs the c++filt of the PATH with -_ (--strip-underscore) before its own
    arguments, as a c++filt that strips a leading underscore by default on its platform does (the LLVM-based c++filt
    of older Xcode toolchains on macOS: AppleClang 17's in the macOS CI job), and returns the directory to put first in
    the PATH, or None when the c++filt of the PATH does not take -_"""
    real = shutil.which("c++filt")
    if not real:
        return None
    probe = subprocess.run([real, "-_"], input="__Z1fv\n", capture_output=True, text=True)
    if probe.returncode or probe.stdout.strip() != "f()":
        return None
    bindir = os.path.join(tmp, "bin")
    os.mkdir(bindir)
    shim = os.path.join(bindir, "c++filt")
    with open(shim, "w") as f:
        f.write('#!/bin/sh\nexec "%s" -_ "$@"\n' % real)
    os.chmod(shim, 0o755)
    return bindir


class UnderscoreStrippingCxxfiltTest(unittest.TestCase):
    """the names are demangled also with a c++filt that strips a leading underscore by default: the names that the
    check reads have no platform underscore, so it must not strip one (qore#8546: the macOS CI job found no C++ hook)"""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        bindir = stripping_cxxfilt(tmp.name)
        if not bindir:
            self.skipTest("no c++filt that takes -_ (--strip-underscore)")
        patcher = mock.patch.dict(os.environ, {"PATH": bindir + os.pathsep + os.environ.get("PATH", "")})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.shim = os.path.join(bindir, "c++filt")

    def test_the_stand_in_strips(self):
        # the stand-in leaves an ELF name mangled without -n, as the c++filt of the macOS CI job did
        self.assertEqual(self.shim, shutil.which("c++filt"))
        out = subprocess.run([self.shim], input="_Z21qore_dbg_cxx_functionv\n", capture_output=True, text=True,
                             check=True).stdout
        self.assertEqual("_Z21qore_dbg_cxx_functionv\n", out)

    def test_demangle(self):
        self.assertEqual(["qore_dbg_cxx_function()", "qore_class_private::dbg_class_release", "qore_dbg_atomic"],
                         checker.demangle(["_Z21qore_dbg_cxx_functionv", "_ZN18qore_class_private17dbg_class_releaseE",
                                           "qore_dbg_atomic"]))

    def test_demangled_hooks(self):
        for nm, fmt in ((ELF_NM, "elf"), (MACHO_NM, "macho")):
            names = checker.demangle(checker.parse_nm(nm, fmt))
            hooks = sorted({q for q in map(checker.qualified_name, names) if checker.is_hook(q)})
            self.assertEqual(["qore_class_private::dbg_class_release", "qore_dbg_atomic", "qore_dbg_cxx_function",
                              "qore_dbg_exported_hook", "qore_rt_dbg_step"], hooks, fmt)


class CxxLibraryTest(unittest.TestCase):
    """the C++ hooks of a real library compiled here with the C++ compiler are found with the nm and c++filt of the
    platform (skipped without them)"""

    SOURCE = """\
__attribute__((visibility("hidden"))) int qore_dbg_hidden_cxx_hook(int i) { return i; }
int qore_dbg_cxx_hook(int i) { return qore_dbg_hidden_cxx_hook(i) + 1; }
namespace ns {
class C {
public:
    static int dbg_member_hook(const char* s);
};
int C::dbg_member_hook(const char* s) { return s ? 1 : 0; }
}
extern "C" int qore_dbg_c_hook(void) { return 2; }
int not_a_cxx_hook(long l) { return (int)l; }
"""

    def setUp(self):
        cxx = shutil.which("c++")
        if not cxx or not shutil.which("nm") or not shutil.which("c++filt"):
            self.skipTest("c++, nm and c++filt are required")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name
        src = os.path.join(tmp.name, "hooks.cpp")
        with open(src, "w") as f:
            f.write(self.SOURCE)
        self.lib = os.path.join(tmp.name, "libhooks.dylib" if os.uname().sysname == "Darwin" else "libhooks.so")
        subprocess.run([cxx, "-shared", "-fPIC", "-o", self.lib, src], check=True)

    def test_exported_hooks(self):
        self.assertEqual(["ns::C::dbg_member_hook", "qore_dbg_c_hook", "qore_dbg_cxx_hook"],
                         checker.exported_hooks(self.lib))

    def test_exported_hooks_with_an_underscore_stripping_cxxfilt(self):
        bindir = stripping_cxxfilt(self.tmp)
        if not bindir:
            self.skipTest("no c++filt that takes -_ (--strip-underscore)")
        with mock.patch.dict(os.environ, {"PATH": bindir + os.pathsep + os.environ.get("PATH", "")}):
            self.assertEqual(["ns::C::dbg_member_hook", "qore_dbg_c_hook", "qore_dbg_cxx_hook"],
                             checker.exported_hooks(self.lib))


class AllowlistTest(unittest.TestCase):
    """the allowlist names debug hooks, one per line"""

    def write(self, text):
        fd, path = tempfile.mkstemp(suffix=".txt")
        self.addCleanup(os.unlink, path)
        with os.fdopen(fd, "w") as f:
            f.write(text)
        return path

    def test_entries_and_comments(self):
        path = self.write("# comment\n\nqore_dbg_a  # why\nC::dbg_b\n")
        self.assertEqual({"qore_dbg_a", "C::dbg_b"}, checker.read_allowlist(path))

    def test_entry_that_is_not_a_hook(self):
        with self.assertRaisesRegex(ValueError, ":1: expected the qualified name of a debug hook"):
            checker.read_allowlist(self.write("not_a_hook\n"))

    def test_entry_with_parameters(self):
        with self.assertRaisesRegex(ValueError, ":2: expected"):
            checker.read_allowlist(self.write("qore_dbg_a\nqore_dbg_b(int x)\n"))

    def test_repository_allowlist(self):
        names = checker.read_allowlist(checker.DEFAULT_ALLOWLIST)
        # the deliberate extern "C" DLLEXPORT hooks that the JIT and qcc call by name
        self.assertIn("qore_rt_dbg_step", names)
        # hooks that only libqore uses are hidden, never listed (qore#8546)
        for name in ("qore_dbg_keep_pending_entry", "qore_dbg_ir_inline_method_decline",
                     "qore_dbg_unix_pin_no_thread_cwd"):
            self.assertNotIn(name, names)


class LibraryTest(unittest.TestCase):
    """the check reads the export list of a real library with the platform's nm"""

    SOURCE = """\
__attribute__((visibility("hidden"))) int qore_dbg_hidden_flag = 0;
__attribute__((visibility("hidden"))) int qore_dbg_hidden_hook(void) { return qore_dbg_hidden_flag; }
int qore_dbg_exported_flag = 1;
int qore_dbg_exported_hook(void) { return qore_dbg_hidden_hook() + qore_dbg_exported_flag; }
int qore_rt_dbg_allowed_hook(void) { return 2; }
int not_a_hook(void) { return 3; }
"""

    def setUp(self):
        cc = shutil.which("cc")
        if not cc or not shutil.which("nm") or not shutil.which("c++filt"):
            self.skipTest("cc, nm and c++filt are required")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        src = os.path.join(tmp.name, "hooks.c")
        with open(src, "w") as f:
            f.write(self.SOURCE)
        self.lib = os.path.join(tmp.name, "libhooks.dylib" if os.uname().sysname == "Darwin" else "libhooks.so")
        subprocess.run([cc, "-shared", "-fPIC", "-o", self.lib, src], check=True)
        self.allowlist = os.path.join(tmp.name, "allow.txt")
        with open(self.allowlist, "w") as f:
            f.write("qore_rt_dbg_allowed_hook\nqore_dbg_not_in_the_library\n")

    def test_exported_hooks(self):
        self.assertEqual(["qore_dbg_exported_flag", "qore_dbg_exported_hook", "qore_rt_dbg_allowed_hook"],
                         checker.exported_hooks(self.lib))

    def test_check_reports_the_unlisted_hooks(self):
        self.assertEqual(["qore_dbg_exported_flag", "qore_dbg_exported_hook"],
                         checker.check(self.lib, checker.read_allowlist(self.allowlist)))

    def test_main_fails(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = checker.main([self.lib, "--allowlist", self.allowlist])
        self.assertEqual(1, rc)
        self.assertIn("  qore_dbg_exported_flag\n", out.getvalue())
        self.assertNotIn("qore_rt_dbg_allowed_hook", out.getvalue())

    def test_main_passes(self):
        with open(self.allowlist, "a") as f:
            f.write("qore_dbg_exported_flag\nqore_dbg_exported_hook\n")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = checker.main([self.lib, "--allowlist", self.allowlist])
        self.assertEqual(0, rc)
        self.assertIn("no debug hook is exported except the listed ones", out.getvalue())

    def test_not_a_library(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = checker.main([self.allowlist, "--allowlist", self.allowlist])
        self.assertEqual(2, rc)
        self.assertIn("neither an ELF nor a Mach-O file", err.getvalue())


@unittest.skipUnless(build_library(), "no libqore build in %s (QORE_TEST_BUILD_DIR)" % BUILD_DIR)
class LibqoreExportsTest(unittest.TestCase):
    """the libqore of the build exports no debug hook that the allowlist does not list"""

    def test_libqore(self):
        if not shutil.which("nm") or not shutil.which("c++filt"):
            self.skipTest("nm and c++filt are required")
        lib = build_library()
        self.assertEqual([], checker.check(lib, checker.read_allowlist(checker.DEFAULT_ALLOWLIST)),
                         "%s exports unlisted debug hooks" % lib)


if __name__ == "__main__":
    unittest.main()
