# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Tests of tools/check-libqore-exports.py: libqore exports no debug hook except the ones in
libqore-exported-debug-hooks.txt (qore#8546)

The export lists of ELF and Mach-O libraries are read from stand-in nm output; a library compiled here with the C
compiler (skipped without one) shows that a hidden hook is not reported and an exported one is, with the nm of the
platform; and the libqore of the build in QORE_TEST_BUILD_DIR, or in build/ or build-debug/ in this tree, is checked
(failing when QORE_TEST_BUILD_DIR is present in the environment without a libqore or is empty, skipped when no build
exists).
"""

import contextlib
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRIPT = os.path.join(ROOT, "tools", "check-libqore-exports.py")
DEFAULT_BUILD_DIRS = ("build", "build-debug")


def load_checker():
    spec = importlib.util.spec_from_file_location("check_libqore_exports", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


checker = load_checker()


def find_build_library(root=ROOT, build_dir=None):
    """Returns the libqore of build_dir (raising ValueError when empty or absent), or of build/ then build-debug/
    under root (returning None when neither has one)"""
    if build_dir is not None:
        if not build_dir:
            raise ValueError("QORE_TEST_BUILD_DIR is empty; set it to a build directory")
        return checker.find_library(build_dir)
    for name in DEFAULT_BUILD_DIRS:
        try:
            return checker.find_library(os.path.join(root, name))
        except ValueError:
            continue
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

    def test_other_hook_names(self):
        # qore#8563: the builtin functions, the camelCase methods and the classes of debug-only code
        for name in ("f_dbg_node_info", "qore_intern_dbg_keyed_hash_site", "QoreJIT::dbgBgHold", "dbgX",
                     "QoreDbgProcessEndProbe::callback", "QoreDbgStartHold::QoreDbgStartHold",
                     "DbgMemberInitializer::parseInit", "QoreAOTDbgScheduleResult::operator=",
                     "QoreDbgProcessEndProbe"):
            self.assertTrue(checker.is_hook(name), name)
        # the debugger's own classes and the names of other libraries are no hooks
        for name in ("QoreDebugProgram::onStep", "QoreIRBuilder::createDebugStatement", "QoreJIT::dbgmeasure",
                     "QoreJIT::debug", "f_debug_x", "llvm::BasicBlock::getFirstNonPHIOrDbgOrAlloca",
                     "std::dbgX", "QoreDbgless::f"):
            self.assertFalse(checker.is_hook(name), name)

    def test_class_names_with_a_dbg_word(self):
        # qore#8563 fu1: the classes of the sockets, the sandbox and the call dispatcher name their debug-only code
        # with a "Dbg" word after the subsystem, not at the start of the name
        for name in ("QoreSocketDbgConnectFailure::run", "QoreSocketDbgConnectFailureScope::QoreSocketDbgConnectFailureScope",
                     "QoreCallDispatcherDbgUse::QoreCallDispatcherDbgUse", "QoreSandboxDbgDropPolicyHelper::apply",
                     "ThreadLocalProgramData::DbgAttachFrame::DbgAttachFrame", "QoreCallDispatcherDbgUse"):
            self.assertTrue(checker.is_hook(name), name)
        for name in ("QoreSocketDebugX::run", "QoreSocket::connect", "QoreSandboxLimits::check", "Dbgless::f",
                     "QoreCallDispatcher::dispatch"):
            self.assertFalse(checker.is_hook(name), name)

    def test_for_test_names(self):
        # qore#8563 fu1: the methods that only the debug functions use are named "...ForTest"
        for name in ("QoreJIT::lockForSyncCompileForTest", "QoreJIT::syncCompileWaitersForTest"):
            self.assertTrue(checker.is_hook(name), name)
        for name in ("QoreJIT::forTesting", "QoreJIT::ForTestX", "QoreJIT::compile"):
            self.assertFalse(checker.is_hook(name), name)

    def test_template_arguments(self):
        self.assertEqual("", checker.template_arguments("qore_dbg_f(int, char const*)"))
        self.assertEqual("QoreDbgSlot, std::allocator<QoreDbgSlot>", checker.template_arguments(
            "std::vector<QoreDbgSlot, std::allocator<QoreDbgSlot> >::resize(unsigned long)"))
        # the parentheses of a lambda are inside the brackets; those of the parameters end the arguments
        self.assertEqual("C::dbgF(int)::{lambda()#1}", checker.template_arguments(
            "void std::condition_variable::wait<C::dbgF(int)::{lambda()#1}>(std::unique_lock<std::mutex>&, X)"))

    def test_template_instances_of_debug_only_types(self):
        # qore#8563 fu1: an instance of a std template for a debug-only type, or for a lambda of a debug-only function,
        # is exported as the type is, and is a debug hook although its name is not one
        names = {
            "std::vector<QoreDbgScanSlot, std::allocator<QoreDbgScanSlot> >::resize(unsigned long)":
                "std::vector::resize<QoreDbgScanSlot>",
            "std::vector<ThreadLocalProgramData::DbgAttachFrame, std::allocator<ThreadLocalProgramData::DbgAttachFrame> >"
            "::back()": "std::vector::back<ThreadLocalProgramData::DbgAttachFrame>",
            "std::__new_allocator<QoreDbgScanSlot>::allocate(unsigned long, void const*)":
                "std::__new_allocator::allocate<QoreDbgScanSlot>",
            "void std::condition_variable::wait<qore_socket_private::dbgWaitForCloseLockWait(int, "
            "std::function<bool ()> const&)::{lambda()#1}>(std::unique_lock<std::mutex>&, "
            "qore_socket_private::dbgWaitForCloseLockWait(int, std::function<bool ()> const&)::{lambda()#1})":
                "std::condition_variable::wait<qore_socket_private::dbgWaitForCloseLockWait>",
            "bool std::condition_variable::wait_for<long, std::ratio<1l, 1l>, QoreDbgFinishHoldReleaser::"
            "~QoreDbgFinishHoldReleaser()::{lambda()#1}>(std::unique_lock<std::mutex>&, std::chrono::duration<long, "
            "std::ratio<1l, 1l> > const&, QoreDbgFinishHoldReleaser::~QoreDbgFinishHoldReleaser()::{lambda()#1})":
                "std::condition_variable::wait_for<QoreDbgFinishHoldReleaser>",
            # a name that is a hook itself is reported as it is
            "QoreJIT::dbgBgHold(int)": "QoreJIT::dbgBgHold",
        }
        for sig, expected in names.items():
            self.assertEqual(expected, checker.hook_name(sig), sig)
        # templates of other types, and functions that only take a debug-only type, are no hooks
        for sig in ("std::vector<int, std::allocator<int> >::resize(unsigned long)",
                    "std::unique_lock<std::mutex>::unlock()",
                    "void std::condition_variable::wait<ThreadPool::waitStopped()::{lambda()#1}>(X, Y)",
                    "QoreRuntime::use(QoreDbgScanSlot&)"):
            self.assertIsNone(checker.hook_name(sig), sig)

    def test_libcxx_names(self):
        # the names of libc++ (std::__1, "[abi:...]" tags, 'lambda'()) are reported as those of libstdc++, so one
        # allowlist serves both
        names = {
            "void std::__1::allocator_traits<std::__1::allocator<QoreDbgVisibleSlot>>::construct[abi:ne190102]"
            "<QoreDbgVisibleSlot, QoreDbgVisibleSlot, 0>(std::__1::allocator<QoreDbgVisibleSlot>&, "
            "QoreDbgVisibleSlot*, QoreDbgVisibleSlot&&)": "std::allocator_traits::construct<QoreDbgVisibleSlot>",
            "QoreDbgVisibleSlot* std::__1::vector<QoreDbgVisibleSlot, std::__1::allocator<QoreDbgVisibleSlot>>::"
            "__emplace_back_slow_path<QoreDbgVisibleSlot>(QoreDbgVisibleSlot&&)":
                "std::vector::__emplace_back_slow_path<QoreDbgVisibleSlot>",
            "void std::__1::__introsort<std::__1::_ClassicAlgPolicy, Waiter::dbgSortSlots(std::__1::vector<int, "
            "std::__1::allocator<int>>&)::'lambda'(int, int)&, int*, false>(int*, int*, Waiter::dbgSortSlots("
            "std::__1::vector<int, std::__1::allocator<int>>&)::'lambda'(int, int)&, "
            "std::__1::iterator_traits<int*>::difference_type, bool)": "std::__introsort<Waiter::dbgSortSlots>",
            "void std::condition_variable::wait<Waiter::dbgWaitReady()::'lambda'()>(std::unique_lock<std::mutex>&, "
            "Waiter::dbgWaitReady()::'lambda'())": "std::condition_variable::wait<Waiter::dbgWaitReady>",
            # libstdc++'s inline namespace and ABI tag
            "std::__cxx11::list<QoreDbgSlot, std::allocator<QoreDbgSlot> >::_M_clear[abi:cxx11]()":
                "std::list::_M_clear<QoreDbgSlot>",
        }
        for sig, expected in names.items():
            self.assertEqual(expected, checker.hook_name(sig), sig)
        # a hook of ours keeps its name; std names that are no inline namespace are kept
        self.assertEqual("QoreJIT::dbgBgHold", checker.normalize("QoreJIT::dbgBgHold"))
        self.assertEqual("std::vector::push_back", checker.normalize("std::__1::vector::push_back[abi:ne190102]"))
        self.assertEqual("std::__detail::f", checker.normalize("std::__detail::f"))
        self.assertEqual("ns::__1::f", checker.normalize("ns::__1::f"))
        self.assertIsNone(checker.hook_name("std::__1::vector<int, std::__1::allocator<int>>::push_back[abi:ne190102]"
                                            "(int&&)"))

    def test_template_arguments_in_foreign_namespaces(self):
        # qore#8563 fu2: a template argument from llvm, std or __gnu_cxx is not ours, whatever it is called: the
        # library instantiates such templates for its own use (the LLVM debug records of the JIT)
        for sig in ("std::vector<llvm::DbgVariableRecord*, std::allocator<llvm::DbgVariableRecord*> >::push_back"
                    "(llvm::DbgVariableRecord* const&)",
                    "llvm::SmallVectorImpl<llvm::DbgVariableIntrinsic*>::clear()",
                    "bool llvm::isa_impl_cl<llvm::DbgDeclareInst, llvm::Instruction const*>::doit(llvm::Instruction "
                    "const*)",
                    "std::vector<std::dbgX, std::allocator<std::dbgX> >::size() const",
                    "__gnu_cxx::__normal_iterator<llvm::DbgLabelInst*, std::vector<llvm::DbgLabelInst*, "
                    "std::allocator<llvm::DbgLabelInst*> > >::operator++()"):
            self.assertIsNone(checker.template_hook(sig), sig)
            self.assertIsNone(checker.hook_name(sig), sig)
        # a debug-only class of ours next to a foreign argument is still found
        sig = "std::map<llvm::DbgVariableRecord*, QoreDbgSlot, std::less<llvm::DbgVariableRecord*> >::clear()"
        self.assertEqual("QoreDbgSlot", checker.template_hook(sig), sig)
        self.assertEqual("std::map::clear<QoreDbgSlot>", checker.hook_name(sig), sig)
        # a real instance for a debug-only type of Qore is still reported
        sig = ("std::vector<ThreadLocalProgramData::DbgAttachFrame, std::allocator<ThreadLocalProgramData::"
               "DbgAttachFrame> >::push_back(ThreadLocalProgramData::DbgAttachFrame const&)")
        self.assertEqual("ThreadLocalProgramData::DbgAttachFrame", checker.template_hook(sig), sig)
        self.assertEqual("std::vector::push_back<ThreadLocalProgramData::DbgAttachFrame>", checker.hook_name(sig), sig)

    def test_is_foreign(self):
        for name in ("llvm::DbgVariableRecord", "std::dbgX", "__gnu_cxx::dbg_x", "std"):
            self.assertTrue(checker.is_foreign(name), name)
        for name in ("QoreDbgX", "ns::std::x", "stdx::Y", "llvmx::Dbg", "C::llvm"):
            self.assertFalse(checker.is_foreign(name), name)

    @unittest.skipUnless(shutil.which("c++filt"), "no c++filt")
    def test_demangled_hooks(self):
        names = checker.demangle(checker.parse_nm(ELF_NM, "elf"))
        hooks = sorted({q for q in map(checker.hook_name, names) if q})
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

    def test_template_instance_entries(self):
        path = self.write("std::vector::resize<ThreadLocalProgramData::DbgAttachFrame>  # why\n")
        self.assertEqual({"std::vector::resize<ThreadLocalProgramData::DbgAttachFrame>"}, checker.read_allowlist(path))
        # the argument must be a debug hook
        with self.assertRaisesRegex(ValueError, ":1: expected"):
            checker.read_allowlist(self.write("std::vector::resize<int>\n"))
        # an argument from a foreign namespace (llvm, std, __gnu_cxx) is not a Qore debug hook (qore#8563 fu3)
        for bad in ("std::vector::resize<llvm::DbgVariableRecord>",
                    "std::vector::resize<std::dbgX>",
                    "std::vector::resize<__gnu_cxx::dbg_x>"):
            with self.subTest(bad=bad):
                with self.assertRaisesRegex(ValueError, ":1: expected"):
                    checker.read_allowlist(self.write(bad + "\n"))

    def test_entry_with_a_library_spelling(self):
        # an entry with an ABI tag or the inline namespace of a standard library would match no reported name
        for bad in ("std::__1::vector::resize<QoreDbgX>", "std::vector::resize[abi:ne190102]<QoreDbgX>",
                    "std::__cxx11::list::clear<QoreDbgX>"):
            with self.subTest(bad=bad):
                with self.assertRaisesRegex(ValueError, ":1: write the name without the ABI tags"):
                    checker.read_allowlist(self.write(bad + "\n"))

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


class TemplateInstanceLibraryTest(unittest.TestCase):
    """qore#8563 fu1: a C++ library that exports instances of std templates for a debug-only type and for a lambda of a
    debug-only function (the exports that the checker did not see because it skipped every std:: name)

    The planted leaks are found with libstdc++ (GCC) and with libc++ (clang, macOS), although the two export different
    instances under different names: the test asserts on the planted names, not on the instances of one library.
    libc++ hides most of its inline functions (std::condition_variable::wait<Pred> is never exported), and clang gives a
    lambda the visibility of its function, so the wait in the hidden Waiter::dbgWaitReady() leaks only with GCC; the
    std::sort in the visible Waiter::dbgSortSlots() leaks an instance for its lambda with both.

    A hidden type does not hide every instance of a std template for it: GCC gives an instance of a member template of
    a class in a namespace of default visibility (std) the visibility of its class, whatever the visibility of its
    template arguments, and the libstdc++ of GCC 13 (not that of GCC 15) copies and destroys a std::vector of a trivial
    type with such member templates (std::_Destroy_aux<true>::__destroy(), std::__copy_move<...>::__copy_m();
    qore#9367).  The clean variant therefore passes its hidden type in an initializer list, as libqore does
    (q_dbg_wait_scan_complete())."""

    HEADER = """\
#include <algorithm>
#include <condition_variable>
#include <initializer_list>
#include <mutex>
#include <vector>
#define HIDDEN __attribute__((visibility("hidden")))
struct QoreDbgVisibleSlot { int x; };
struct HIDDEN QoreDbgHiddenSlot { int x; };
struct HIDDEN DbgDescending { bool operator()(int a, int b) const { return a > b; } };
struct Waiter {
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
"""

    #: the leaks: a std::vector of a type that is visible, a lambda of a hidden function as the template argument of
    #: wait() (exported by GCC only), and a visible debug method that passes a lambda to std::sort
    LEAKS = HEADER + """\
    HIDDEN void dbgWaitReady() {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [this] { return ready; });
    }
    void dbgSortSlots(std::vector<int>& v) { std::sort(v.begin(), v.end(), [](int a, int b) { return a > b; }); }
};
std::vector<QoreDbgVisibleSlot> make_slots() { std::vector<QoreDbgVisibleSlot> v; v.push_back({1}); return v; }
void use_waiter(Waiter& w, std::vector<int>& v) { w.dbgWaitReady(); w.dbgSortSlots(v); }
"""

    #: the same code with the types and the function hidden, the wait written as a loop, the sort given a
    #: comparator of a hidden type and the slots passed in an initializer list, not a std::vector
    CLEAN = HEADER + """\
    HIDDEN void dbgWaitReady() {
        std::unique_lock<std::mutex> l(m);
        while (!ready) {
            cv.wait(l);
        }
    }
    HIDDEN void dbgSortSlots(std::vector<int>& v) { std::sort(v.begin(), v.end(), DbgDescending()); }
};
HIDDEN int sum_slots(std::initializer_list<QoreDbgHiddenSlot> slots) {
    int n = 0;
    for (const QoreDbgHiddenSlot& s : slots) {
        n += s.x;
    }
    return n;
}
int use_slots() { return sum_slots({{1}, {2}}); }
void use_waiter(Waiter& w, std::vector<int>& v) { w.dbgWaitReady(); w.dbgSortSlots(v); }
"""

    #: the names that the planted code gives the exports that leak
    PLANTED = ("QoreDbgVisibleSlot", "Waiter::dbgWaitReady", "Waiter::dbgSortSlots")

    #: a hidden type as the template argument of a member template of an explicit specialization in a namespace of
    #: default visibility, the form of the helpers of the libstdc++ of GCC 13 that copy and destroy a std::vector of a
    #: trivial type (std::_Destroy_aux<true>::__destroy()); GCC exports the instance, clang hides it
    MEMBER_TEMPLATE = """\
#define HIDDEN __attribute__((visibility("hidden")))
namespace dflt __attribute__((visibility("default"))) {
template<bool> struct Aux { template<typename T> static int get(T* p) { return 0; } };
template<> struct Aux<true> { template<typename T> static int get(T* p) { return p->x; } };
}
struct HIDDEN QoreDbgMemberSlot { int x; };
HIDDEN int read_slot(QoreDbgMemberSlot* s) { return dflt::Aux<true>::get(s); }
int use_slot() { QoreDbgMemberSlot s{1}; return read_slot(&s); }
"""

    #: the name that is reported for the instance of MEMBER_TEMPLATE
    MEMBER_TEMPLATE_HOOK = "dflt::Aux::get<QoreDbgMemberSlot>"

    #: a name of a function of the standard library: an identifier or an operator ("operator*", "operator-",
    #: "operator==", "operator()": __gnu_cxx::__normal_iterator::operator*<QoreDbgVisibleSlot> with libstdc++ 13)
    STD_NAME = r"(?:std|__gnu_cxx)::(?:[\w~]+::)*(?:[\w~]+|operator(?:\(\)|\[\]|[^\w\s<>()]+))"

    def build(self, source):
        cxx = shutil.which("c++")
        if not cxx or not shutil.which("nm") or not shutil.which("c++filt"):
            self.skipTest("c++, nm and c++filt are required")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        src = os.path.join(tmp.name, "templates.cpp")
        with open(src, "w") as f:
            f.write(source)
        lib = os.path.join(tmp.name, "libtemplates.dylib" if os.uname().sysname == "Darwin" else "libtemplates.so")
        subprocess.run([cxx, "-std=c++17", "-shared", "-fPIC", "-o", lib, src], check=True)
        return lib

    @staticmethod
    def exports(lib):
        """Returns the demangled names of the symbols that the library exports, read independently of
        exported_hooks()"""
        fmt = checker.object_format(lib)
        out = subprocess.run(checker.nm_command(fmt, lib), capture_output=True, text=True, check=True).stdout
        return checker.demangle(checker.parse_nm(out, fmt))

    def test_the_leaks_are_found(self):
        lib = self.build(self.LEAKS)
        hooks = checker.exported_hooks(lib)
        # an instance of a std template for the visible type, the visible debug method, and an instance of a std
        # template for its lambda
        self.assertTrue([h for h in hooks if re.fullmatch(r"std::[\w:]+<QoreDbgVisibleSlot>", h)], hooks)
        self.assertIn("Waiter::dbgSortSlots", hooks)
        self.assertTrue([h for h in hooks if re.fullmatch(r"std::[\w:]+<Waiter::dbgSortSlots>", h)], hooks)
        for name in hooks:
            # every reported name is the visible debug method, or an instance of a template of the standard library
            # (std, or libstdc++'s __gnu_cxx) for a planted name, without the ABI tags and the inline namespace of the
            # standard library (libc++: std::__1, [abi:...])
            self.assertTrue(name == "Waiter::dbgSortSlots"
                            or re.fullmatch(r"%s<(?:%s)>" % (self.STD_NAME, "|".join(self.PLANTED)), name), name)
            self.assertNotRegex(name, r"\[abi:|^std::__(?:\d+|cxx11)::")
        # every export that names a planted type or function is reported: also the instances that only one standard
        # library exports (the wait<> for the lambda of the hidden Waiter::dbgWaitReady() with GCC)
        leaks = [sig for sig in self.exports(lib) if any(p in sig for p in self.PLANTED)]
        self.assertTrue(leaks)
        for sig in leaks:
            self.assertIsNotNone(checker.hook_name(sig), sig)

    def test_main_fails_for_the_leaks(self):
        lib = self.build(self.LEAKS)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = checker.main([lib])
        self.assertEqual(1, rc)
        self.assertIn("\n  Waiter::dbgSortSlots\n", out.getvalue())
        self.assertRegex(out.getvalue(), r"(?m)^  std::[\w:]+<QoreDbgVisibleSlot>$")
        self.assertRegex(out.getvalue(), r"(?m)^  std::[\w:]+<Waiter::dbgSortSlots>$")

    def test_std_name(self):
        """the names of the instances that a C++ standard library exports for a planted type are standard library
        names, operators included"""
        for name in ("std::vector::push_back", "std::_Destroy_aux::__destroy", "std::vector::~vector",
                     "__gnu_cxx::__normal_iterator::operator*", "__gnu_cxx::operator-", "__gnu_cxx::operator==",
                     "std::__new_allocator::operator()", "std::vector::operator[]"):
            self.assertRegex(name + "<QoreDbgVisibleSlot>", r"^%s<QoreDbgVisibleSlot>$" % self.STD_NAME)
        for name in ("Waiter::dbgSortSlots", "llvm::vector::push_back", "std::vector::push_back x",
                     "std::vector::operator* x", "std::"):
            self.assertNotRegex(name + "<QoreDbgVisibleSlot>", r"^%s<QoreDbgVisibleSlot>$" % self.STD_NAME)

    @staticmethod
    def is_gcc():
        """Returns true if c++ is GCC (not clang, which also defines __GNUC__)"""
        out = subprocess.run([shutil.which("c++"), "-dM", "-E", "-x", "c++", os.devnull], capture_output=True,
                             text=True, check=True).stdout
        return "#define __GNUC__ " in out and "__clang__" not in out

    def test_a_member_template_exports_a_hidden_type(self):
        lib = self.build(self.MEMBER_TEMPLATE)
        leaks = [sig for sig in self.exports(lib) if "QoreDbgMemberSlot" in sig]
        if self.is_gcc():
            # GCC exports the instance for the hidden type: hiding the type does not hide it
            self.assertTrue(leaks)
        # an instance that the library exports is reported
        for sig in leaks:
            self.assertEqual(self.MEMBER_TEMPLATE_HOOK, checker.hook_name(sig), sig)
        self.assertEqual([self.MEMBER_TEMPLATE_HOOK] if leaks else [], checker.exported_hooks(lib))

    def test_hidden_type_and_a_loop_export_nothing(self):
        lib = self.build(self.CLEAN)
        self.assertEqual([], checker.exported_hooks(lib))
        # the clean variant exports none of the leaks, with either standard library
        self.assertEqual([], [sig for sig in self.exports(lib) if any(p in sig for p in self.PLANTED)])


class BuildLibraryLookupTest(unittest.TestCase):
    """build library discovery: explicit QORE_TEST_BUILD_DIR (including empty), then build/, then build-debug/
    (qore#8928, matching examples/test/runner/qore_executable.py qore#8698)"""

    def make_lib(self, directory, name="libqore.so.1"):
        os.makedirs(directory, exist_ok=True)
        path = os.path.join(directory, name)
        with open(path, "wb") as f:
            f.write(b"")
        return path

    def test_finds_build_dir_and_prefers_it_over_build_debug(self):
        with tempfile.TemporaryDirectory() as root:
            rel = self.make_lib(os.path.join(root, "build"))
            self.make_lib(os.path.join(root, "build-debug"))
            self.assertEqual(rel, find_build_library(root))

    def test_finds_build_debug_dir(self):
        with tempfile.TemporaryDirectory() as root:
            dbg = self.make_lib(os.path.join(root, "build-debug"))
            self.assertEqual(dbg, find_build_library(root))
            # an empty build/ directory does not hide build-debug/
            os.mkdir(os.path.join(root, "build"))
            self.assertEqual(dbg, find_build_library(root))

    def test_explicit_dir_lookup(self):
        with tempfile.TemporaryDirectory() as root:
            self.make_lib(os.path.join(root, "build"))
            explicit_dir = os.path.join(root, "custom-build")
            explicit_lib = self.make_lib(explicit_dir, "libqore.1.dylib")
            self.assertEqual(explicit_lib, find_build_library(root, explicit_dir))

    def test_explicit_dir_without_library_raises_and_fails_test(self):
        with tempfile.TemporaryDirectory() as root:
            # control premise: both default dirs have libraries, so any fallback would silently pass
            self.assertTrue(os.path.isfile(self.make_lib(os.path.join(root, "build"))))
            self.assertTrue(os.path.isfile(self.make_lib(os.path.join(root, "build-debug"))))
            empty_dir = os.path.join(root, "empty-build")
            os.mkdir(empty_dir)
            missing_dir = os.path.join(root, "no-such-build")
            symlink_dir = os.path.join(root, "symlink-only-build")
            os.mkdir(symlink_dir)
            os.symlink("libqore.so.1", os.path.join(symlink_dir, "libqore.so"))
            for bad in ("", empty_dir, missing_dir, symlink_dir):
                with self.assertRaises(ValueError):
                    find_build_library(root, bad)
                with mock.patch.dict(os.environ, {"QORE_TEST_BUILD_DIR": bad}), mock.patch.object(
                        sys.modules[__name__], "ROOT", root):
                    res = unittest.TestResult()
                    LibqoreExportsTest("test_libqore").run(res)
                self.assertEqual(1, len(res.failures), repr(bad))
                self.assertEqual(0, len(res.errors), repr(bad))
                self.assertEqual(0, len(res.skipped), repr(bad))
                self.assertIn("QORE_TEST_BUILD_DIR=%r" % (bad,), res.failures[0][1])

    def test_plain_run_without_any_build_skips_with_reason(self):
        with tempfile.TemporaryDirectory() as root:
            self.assertIsNone(find_build_library(root))
            env = {k: v for k, v in os.environ.items() if k != "QORE_TEST_BUILD_DIR"}
            with mock.patch.dict(os.environ, env, clear=True), mock.patch.object(
                    sys.modules[__name__], "ROOT", root):
                res = unittest.TestResult()
                LibqoreExportsTest("test_libqore").run(res)
            self.assertEqual(0, len(res.failures))
            self.assertEqual(0, len(res.errors))
            self.assertEqual(1, len(res.skipped))
            reason = res.skipped[0][1]
            self.assertIn("build", reason)
            self.assertIn("build-debug", reason)
            self.assertIn("QORE_TEST_BUILD_DIR", reason)


@unittest.skipUnless(sys.platform.startswith("linux"), "checks ELF symbol visibility")
class AotDotTargetTest(unittest.TestCase):
    def test_no_hidden_imports(self):
        # GCC 16 at -O3 can devirtualize the signature formatter and introduce a reference to a hidden
        # libqore function even when the Debug executable links (qore#9687). Only generated headers are needed.
        build = os.environ.get("QORE_TEST_BUILD_DIR")
        dirs = [build] if build else [os.path.join(ROOT, d) for d in DEFAULT_BUILD_DIRS]
        build = next((d for d in dirs if os.path.isfile(os.path.join(d, "include/qore/intern/unix-config.h"))), None)
        if not build:
            self.skipTest("no configured Qore build")
        if not shutil.which("c++") or not shutil.which("readelf"):
            self.skipTest("c++ and readelf are required")
        with tempfile.TemporaryDirectory() as tmp:
            obj = os.path.join(tmp, "aot_dot_target.o")
            subprocess.run(["c++", "-std=c++20", "-O3", "-DNDEBUG", "-fno-strict-aliasing",
                            "-DHAVE_UNIX_CONFIG_H", "-D_QORE_LIB_INTERN", "-I" + build,
                            "-I" + os.path.join(build, "include"), "-I" + os.path.join(ROOT, "include"),
                            "-c", os.path.join(ROOT, "examples/test/ir/aot_dot_target.cpp"), "-o", obj], check=True)
            # nm -u lists the imports but does not show their visibility.
            symbols = subprocess.check_output(["readelf", "-Ws", obj], text=True, env=dict(os.environ, LC_ALL="C"))
            self.assertEqual([], [line for line in symbols.splitlines() if re.search(r"\bHIDDEN\s+UND\b", line)])


class LibqoreExportsTest(unittest.TestCase):
    """the libqore of the build exports no debug hook that the allowlist does not list"""

    def test_libqore(self):
        explicit = os.environ.get("QORE_TEST_BUILD_DIR")
        err = None
        try:
            lib = find_build_library(ROOT, explicit)
        except ValueError as e:
            err = str(e)
        if err is not None:
            self.fail("QORE_TEST_BUILD_DIR=%r: %s" % (explicit, err))
        if lib is None:
            dirs = ", ".join(os.path.join(ROOT, d) for d in DEFAULT_BUILD_DIRS)
            self.skipTest("no libqore build in %s (set QORE_TEST_BUILD_DIR to check another)" % dirs)
        if not shutil.which("nm") or not shutil.which("c++filt"):
            self.skipTest("nm and c++filt are required")
        self.assertEqual([], checker.check(lib, checker.read_allowlist(checker.DEFAULT_ALLOWLIST)),
                         "%s exports unlisted debug hooks" % lib)


if __name__ == "__main__":
    unittest.main()
