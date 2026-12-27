#!/usr/bin/env python3
"""The CI test jobs expose only the native modules that the qore under test loads.

test-ubuntu.sh, test-alpine.sh and test-macos.sh give the tests the native modules of the image through a link farm
(qore_ci_native_module_farm in examples/test/docker_test/ci-native-modules.sh).  A module built for a module API that
the qore under test does not load is refused by the loader, which reports it as not found; the tests that needed it
then failed instead of skipping, as in pipeline 64230, whose qore loaded module API 2.1 while the image's modules
were built for 2.0.  The farm leaves such a module out, so that it is absent, as on a host without it.

A module of the image that has no build for a module API that the qore loads fails the job instead, as its tests
would be skipped and the job would pass without them (pipeline 64250, whose 34 native modules were all built for
2.0), unless QORE_CI_NATIVE_MODULE_API_TRANSITION=1 is set for a batch that changes the module API; the job then
names the modules at the start and again after the tests (qore_ci_native_module_notice).

The cases run the function with a stand-in for qore that prints the module APIs it is given, and, when there is a
build (QORE_TEST_BUILD_DIR, or build/ in this tree), with the qore of the build.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
HELPER = ROOT / "examples/test/docker_test/ci-native-modules.sh"

BUILD_DIR = Path(os.environ.get("QORE_TEST_BUILD_DIR", str(ROOT / "build")))
LIBQORE = next((BUILD_DIR / name for name in ("libqore.so", "libqore.dylib") if (BUILD_DIR / name).exists()), None)
HAVE_QORE = (BUILD_DIR / "qore").exists() and LIBQORE is not None

# the shells that the function runs in: sh, bash, and dash where it is installed (sh is dash on Debian and Ubuntu,
# and bash on macOS)
SHELLS = ("sh", "bash") + (("dash",) if shutil.which("dash") else ())


class NativeModuleFarmTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="qore-ci-native-modules-")
        self.root = Path(self.tmp.name)
        self.farm = self.root / "farm"
        self.farm.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def fake_qore(self, output, rc=0):
        """Returns a stand-in for qore whose --module-apis option prints the given text and exits with the given
        status"""
        path = self.root / "qore"
        path.write_text("#!/bin/sh\n"
                        "[ \"$1\" = \"--module-apis\" ] || { echo \"unexpected arguments: $*\" >&2; exit 2; }\n"
                        f"printf '%s' '{output}'\n"
                        f"exit {rc}\n")
        path.chmod(0o755)
        return path

    def fake_getconf(self, output, rc=0):
        """Returns a PATH whose getconf prints the given GNU_LIBC_VERSION and exits with the given status (a getconf
        that fails prints an error, as musl's does), so that the valgrind options of the gate command do not depend
        on the glibc of the host"""
        directory = self.root / "getconf-bin"
        directory.mkdir(exist_ok=True)
        getconf = directory / "getconf"
        getconf.write_text("#!/bin/sh\n"
                           "[ \"$1\" = GNU_LIBC_VERSION ] || { echo \"unexpected arguments: $*\" >&2; exit 2; }\n"
                           f"printf '%s\\n' '{output}'\n"
                           f"[ {rc} -eq 0 ] || echo 'getconf: GNU_LIBC_VERSION: unknown variable' >&2\n"
                           f"exit {rc}\n")
        getconf.chmod(0o755)
        return str(directory) + os.pathsep + os.environ.get("PATH", "")

    def fake_uname(self, machine):
        """Returns a directory whose uname prints the given machine for -m, and what the host's prints otherwise"""
        directory = self.root / "uname-bin"
        directory.mkdir(exist_ok=True)
        uname = directory / "uname"
        uname.write_text("#!/bin/sh\n"
                         f"[ \"$*\" = -m ] && {{ echo '{machine}'; exit 0; }}\n"
                         f"exec '{shutil.which('uname')}' \"$@\"\n")
        uname.chmod(0o755)
        return str(directory)

    def module_dir(self, name, files):
        """Makes a module directory with the given (empty) files"""
        path = self.root / name
        path.mkdir()
        for f in files:
            (path / f).touch()
        return path

    def run_farm(self, qore, *dirs, shell="sh", transition=None):
        """Runs the function as the scripts do: sourced, under set -e, then the notice that they print after the
        tests; transition is the value of QORE_CI_NATIVE_MODULE_API_TRANSITION, which is unset if it is None"""
        env = {k: v for k, v in os.environ.items() if k != "QORE_CI_NATIVE_MODULE_API_TRANSITION"}
        if transition is not None:
            env["QORE_CI_NATIVE_MODULE_API_TRANSITION"] = transition
        return subprocess.run([shell, "-c", 'set -e; . "$1"; shift; qore_ci_native_module_farm "$@"; echo done; '
                               'qore_ci_native_module_notice',
                               shell, str(HELPER), str(qore), str(self.farm)] + [str(d) for d in dirs],
                              capture_output=True, text=True, timeout=60, env=env)

    def linked(self):
        return {p.name: os.readlink(p) for p in self.farm.iterdir()}

    def test_gate_companion_sources(self):
        """A compatible native module brings its installed sources, never the image's compiled user modules."""
        self.fake_qore("2.4\n")
        prefix = self.root / "installed prefix"
        native = prefix / "lib" / "x86_64-linux-gnu" / "qore-modules"
        native.mkdir(parents=True)
        user = prefix / "share" / "qore-modules"
        provider = user / "PdfDataProvider"
        provider.mkdir(parents=True)
        for name in ("PdfDataProvider.qm", "Action.qc", "PdfDataProvider.qmod", "pdf-logo.svg"):
            (provider / name).touch()
        (user / "PdfUtil.qm").touch()
        (user / "PdfUtil.qmod").touch()
        (self.root / "qore-external-module-dirs.txt").write_text(str(native) + "\n")
        env = os.environ.copy()
        env.pop("QORE_MODULE_DIR_ONLY", None)
        env.update(TMPDIR=str(self.root), QORE_CI_NATIVE_MODULE_API_TRANSITION="1")
        command = """
            set -eu
            farm=${QORE_MODULE_DIR##*:}
            test "$QORE_MODULE_DIR_ONLY" = 1
            case "$QORE_MODULE_DIR" in *":$PWD/qlib:"*"$farm") ;; *) exit 2 ;; esac
            if [ ! -e "$farm/pdf-api-2.4.qmod" ]; then
                test ! -e "$farm/PdfDataProvider"
                echo "skip: no compatible pdf"
                exit 0
            fi
            test -f "$farm/PdfDataProvider/PdfDataProvider.qm"
            test -f "$farm/PdfDataProvider/Action.qc"
            test -f "$farm/PdfDataProvider/pdf-logo.svg"
            test -f "$farm/PdfUtil.qm"
            test ! -e "$farm/PdfUtil.qmod"
            test ! -e "$farm/PdfDataProvider/PdfDataProvider.qmod"
            echo "found PdfDataProvider"
        """
        for api in (None, "2.3", "2.4"):
            with self.subTest(api=api):
                if api:
                    (native / f"pdf-api-{api}.qmod").touch()
                result = subprocess.run([ROOT / "examples/test/run-with-gate-env.sh", self.root, "sh", "-c", command],
                                        cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                expected = "found PdfDataProvider" if api == "2.4" else "skip: no compatible pdf"
                self.assertIn(expected, result.stdout)
                self.assertEqual([], list(self.root.glob("qore-gate-modules.*")))

    def test_explicit_source_directories(self):
        native = self.module_dir("native", ("addon-api-2.4.qmod",))
        first = self.module_dir("user modules", ("Addon.qm", "Addon.qmod"))
        (first / "Addon").mkdir()
        (first / "Addon" / "Addon.qm").touch()
        second = self.module_dir("other modules", ("Addon.qm", "Extra.qm"))
        result = self.run_farm(self.fake_qore("2.4"), native, first, second)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertTrue((self.farm / "Addon.qm").samefile(first / "Addon.qm"))
        self.assertTrue((self.farm / "Extra.qm").samefile(second / "Extra.qm"))
        self.assertFalse((self.farm / "Addon").exists())
        self.assertFalse((self.farm / "Addon.qmod").exists())

    def test_declared_user_module_dir(self):
        native = self.module_dir("custom-lib", ("addon-api-2.4.qmod",))
        user = self.module_dir("custom-data", ("Addon.qm", "Addon.qmod"))
        qore = self.root / "qore"
        qore.write_text("""#!/bin/sh
case "$1" in
    --module-apis) echo 2.4 ;;
    --module-dir) echo "${0%/*}/custom-lib" ;;
    --user-module-dir) echo "${0%/*}/custom-data" ;;
    *) exit 2 ;;
esac
""")
        qore.chmod(0o755)
        result = self.run_farm(qore, native)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertTrue((self.farm / "Addon.qm").samefile(user / "Addon.qm"))
        self.assertFalse((self.farm / "Addon.qmod").exists())

    def test_gate_command_sees_build_and_compatible_external_drivers(self):
        self.fake_qore("2.4\n")
        host = self.module_dir("installed modules", ("pgsql-api-2.3.qmod", "mysql-api-2.3.qmod",
                                                    "yaml-api-2.4.qmod", "Util.qmod"))
        built = self.root / "modules" / "pgsql"
        built.mkdir(parents=True)
        (built / "pgsql-api-2.4.qmod").touch()
        (self.root / "qore-external-module-dirs.txt").write_text(str(host) + "\n")
        env = {k: v for k, v in os.environ.items()
               if k not in ("QORE_MODULE_DIR_ONLY", "QORE_CI_NATIVE_MODULE_API_TRANSITION")}
        env.update(QORE_DB_CONNSTR_PGSQL="pgsql:user/pass@db", QORE_DB_CONNSTR_MYSQL="mysql:user/pass@db",
                   TMPDIR=str(self.root))
        command = '''
            set -eu
            test "$QORE_MODULE_DIR_ONLY" = 1
            test "$QORE_DB_CONNSTR_PGSQL" = "pgsql:user/pass@db"
            test -z "${QORE_DB_CONNSTR_MYSQL+x}"
            farm=${QORE_MODULE_DIR##*:}
            test -L "$farm/pgsql-api-2.4.qmod"
            test -L "$farm/yaml-api-2.4.qmod"
            test ! -e "$farm/mysql-api-2.3.qmod"
            test ! -e "$farm/Util.qmod"
            exit 19
        '''
        result = subprocess.run([ROOT / "examples/test/run-with-gate-env.sh", self.root, "sh", "-c", command],
                                cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
        self.assertEqual(19, result.returncode, result.stdout + result.stderr)
        self.assertIn("QORE_DB_CONNSTR_MYSQL (mysql)", result.stdout)
        self.assertNotIn("user/pass", result.stdout + result.stderr)
        self.assertEqual([], list(self.root.glob("qore-gate-modules.*")))

    def test_gate_command_valgrind_fair_sched(self):
        """a valgrind that the gate command is or starts schedules its threads fairly, with the caller's options
        last (qore#8560)"""
        self.fake_qore("2.4\n")
        host = self.module_dir("installed modules", ("yaml-api-2.4.qmod",))
        (self.root / "qore-external-module-dirs.txt").write_text(str(host) + "\n")
        for caller, expected in ((None, "--fair-sched=yes"),
                                 ("--num-callers=40 --fair-sched=no", "--fair-sched=yes --num-callers=40 "
                                  "--fair-sched=no")):
            with self.subTest(caller=caller):
                env = {k: v for k, v in os.environ.items() if k != "VALGRIND_OPTS"}
                # a glibc that needs no --keep-debuginfo=yes (see test_gate_command_valgrind_keep_debuginfo)
                env.update(TMPDIR=str(self.root), PATH=self.fake_getconf("glibc 2.42"))
                if caller is not None:
                    env["VALGRIND_OPTS"] = caller
                result = subprocess.run([ROOT / "examples/test/run-with-gate-env.sh", self.root, "sh", "-c",
                                         'printf "%s" "$VALGRIND_OPTS"'],
                                        cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual(expected, result.stdout.splitlines()[-1], result.stdout)

    def test_gate_command_valgrind_keep_debuginfo(self):
        """as run_tests.sh, the gate command adds --keep-debuginfo=yes on glibc 2.38 to 2.41, for the qore#8693
        entries of valgrind.supp, unless the caller gives the option; a getconf that fails is not an affected glibc"""
        self.fake_qore("2.4\n")
        host = self.module_dir("installed modules", ("yaml-api-2.4.qmod",))
        (self.root / "qore-external-module-dirs.txt").write_text(str(host) + "\n")
        cases = [
            # (getconf output, getconf status, the caller's VALGRIND_OPTS, expected options)
            ("glibc 2.38", 0, None, "--fair-sched=yes --keep-debuginfo=yes"),
            ("glibc 2.41", 0, None, "--fair-sched=yes --keep-debuginfo=yes"),
            ("glibc 2.40.2", 0, "--num-callers=40", "--fair-sched=yes --keep-debuginfo=yes --num-callers=40"),
            ("glibc 2.39", 0, "--keep-debuginfo=no", "--fair-sched=yes --keep-debuginfo=no"),
            ("glibc 2.37", 0, None, "--fair-sched=yes"),
            ("glibc 2.42", 0, None, "--fair-sched=yes"),
            ("glibc 2.410", 0, None, "--fair-sched=yes"),
            ("glibc 2.39", 1, None, "--fair-sched=yes"),
            ("", 1, "--num-callers=40", "--fair-sched=yes --num-callers=40"),
            # getconf absent from PATH: a stand-in exits 127, the shell's status for a command not found
            ("", 127, None, "--fair-sched=yes"),
            ("glibc 2.39", 127, "--num-callers=40", "--fair-sched=yes --num-callers=40"),
        ]
        for output, rc, caller, expected in cases:
            with self.subTest(getconf=output, rc=rc, caller=caller):
                env = {k: v for k, v in os.environ.items() if k != "VALGRIND_OPTS"}
                env.update(TMPDIR=str(self.root), PATH=self.fake_getconf(output, rc))
                if caller is not None:
                    env["VALGRIND_OPTS"] = caller
                result = subprocess.run([ROOT / "examples/test/run-with-gate-env.sh", self.root, "sh", "-c",
                                         'printf "%s" "$VALGRIND_OPTS"'],
                                        cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual(expected, result.stdout.splitlines()[-1], result.stdout)
                self.assertNotIn("unknown variable", result.stdout + result.stderr)
                self.assertNotIn("unexpected arguments", result.stdout + result.stderr)

    def test_gate_command_valgrind_openssl_cpu(self):
        """when the gate command is valgrind, on x86_64, OpenSSL runs without the MOVBE bit and so without
        gcm_ghash_avx, whose x XOR x valgrind takes for undefined; any other command, another architecture and a value
        that the caller gives (also an empty one) are left alone"""
        self.fake_qore("2.4\n")
        host = self.module_dir("installed modules", ("yaml-api-2.4.qmod",))
        (self.root / "qore-external-module-dirs.txt").write_text(str(host) + "\n")
        # stand-ins for valgrind and for another command, which print the variable that they get
        directory = self.root / "command-bin"
        directory.mkdir()
        for name in ("valgrind", "valgrind-noguard", "other"):
            command = directory / name
            command.write_text("#!/bin/sh\nprintf '%s: %s' \"$*\" \"${OPENSSL_ia32cap-not set}\"\n")
            command.chmod(0o755)
        no_movbe = "~0x40000000000000"
        cases = [
            # (machine, command, the caller's OPENSSL_ia32cap, expected value)
            ("x86_64", "valgrind", None, no_movbe),
            ("x86_64", str(directory / "valgrind"), None, no_movbe),
            # the caller's value is kept
            ("x86_64", "valgrind", "~0x200000200000000", "~0x200000200000000"),
            ("x86_64", "valgrind", "", ""),
            # another command, also one whose name only starts like valgrind's
            ("x86_64", "other", None, "not set"),
            ("x86_64", "valgrind-noguard", None, "not set"),
            ("x86_64", "other", "~0x1", "~0x1"),
            # another architecture
            ("aarch64", "valgrind", None, "not set"),
            ("arm64", "valgrind", None, "not set"),
            ("aarch64", "valgrind", "~0x1", "~0x1"),
        ]
        for machine, command, caller, expected in cases:
            with self.subTest(machine=machine, command=command, caller=caller):
                env = {k: v for k, v in os.environ.items() if k not in ("VALGRIND_OPTS", "OPENSSL_ia32cap")}
                env.update(TMPDIR=str(self.root),
                           PATH=os.pathsep.join((str(directory), self.fake_uname(machine), os.environ["PATH"])))
                if caller is not None:
                    env["OPENSSL_ia32cap"] = caller
                result = subprocess.run([ROOT / "examples/test/run-with-gate-env.sh", self.root, command, "-q", "x"],
                                        cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual("-q x: " + expected, result.stdout.splitlines()[-1], result.stdout)

    def test_only_loaded_api(self):
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "pgsql-api-2.1.qmod", "xml-api-2.0.qmod",
                                        "yaml-api-2.1.qmod", "SqlUtil.qmod", "Util-1.0.qmod"))
        result = self.run_farm(self.fake_qore("2.1\n"), mods, transition="1")
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual({
            "pgsql-api-2.1.qmod": str(mods / "pgsql-api-2.1.qmod"),
            "yaml-api-2.1.qmod": str(mods / "yaml-api-2.1.qmod"),
        }, self.linked())
        # the modules left out are named with the module API that they were built for
        self.assertIn(f"-- {mods / 'pgsql-api-2.0.qmod'} is not used: it was built for module API 2.0 --",
                      result.stdout)
        self.assertIn(f"-- {mods / 'xml-api-2.0.qmod'} is not used: it was built for module API 2.0 --",
                      result.stdout)
        self.assertIn("-- native modules: this qore loads module API 2.1 --", result.stdout)
        # files that are not native modules are not mentioned
        self.assertNotIn("SqlUtil", result.stdout)
        # the summary gives the coverage of the run
        self.assertIn("-- native modules: 2 exposed, 2 left out (built for another module API): pgsql-api-2.0 "
                      "xml-api-2.0 --", result.stdout)
        self.assertIn("done\n", result.stdout)

    def test_more_than_one_api(self):
        mods = self.module_dir("mods", ("a-api-2.0.qmod", "b-api-2.1.qmod", "c-api-1.3.qmod", "d-api-2.10.qmod"))
        result = self.run_farm(self.fake_qore("2.1, 2.0\n"), mods, transition="1")
        self.assertEqual(0, result.returncode, result.stderr)
        # 2.10 is not 2.1, and 1.3 is not loaded
        self.assertEqual({"a-api-2.0.qmod", "b-api-2.1.qmod"}, set(self.linked()))

    def test_list_without_spaces(self):
        # the items may be separated by a comma alone: they are matched all the same
        mods = self.module_dir("mods", ("a-api-2.0.qmod", "b-api-2.1.qmod", "c-api-1.9.qmod"))
        result = self.run_farm(self.fake_qore("2.0,2.1"), mods, transition="1")
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual({"a-api-2.0.qmod", "b-api-2.1.qmod"}, set(self.linked()))
        self.assertIn("-- native modules: this qore loads module API 2.0, 2.1 --", result.stdout)
        self.assertIn("-- native modules: 2 exposed, 1 left out (built for another module API): c-api-1.9 --",
                      result.stdout)

    # the caller's shell state, set up before the call, and what it is after it: IFS as hexadecimal bytes, then
    # whether pathname expansion is off
    STATE_CASES = {
        "": "ifs=set:20090a\nglob",
        "IFS=:;": "ifs=set:3a\nglob",
        "IFS=;": "ifs=set:\nglob",
        "unset IFS;": "ifs=:\nglob",
        "set -f;": "ifs=set:20090a\nnoglob",
    }

    def shell_state(self, shell, setup, qore, mods):
        """Runs the function in the given shell after the given setup, and returns its exit status and the caller's
        IFS and pathname expansion setting after it"""
        script = ('. "$1"; shift; {setup} qore_ci_native_module_farm "$@" > /dev/null 2>&1; echo "rc=$?"; '
                  'echo "ifs=${{IFS+set}}:$(printf %s "$IFS" | od -An -tx1 | tr -d " \\n")"; '
                  'case $- in *f*) echo noglob ;; *) echo glob ;; esac')
        for f in self.farm.iterdir():
            f.unlink()
        result = subprocess.run([shell, "-c", script.format(setup=setup), shell, str(HELPER), str(qore),
                                 str(self.farm), str(mods)], capture_output=True, text=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stderr)
        rc, state = result.stdout.split("\n", 1)
        return rc, state

    def test_shell_state_restored(self):
        """The caller's IFS (set, empty or unset) and pathname expansion setting are kept"""
        mods = self.module_dir("mods", ("a-api-2.1.qmod",))
        qore = self.fake_qore("2.1, 2.0")
        for shell in SHELLS:
            for setup, expected in self.STATE_CASES.items():
                with self.subTest(shell=shell, setup=setup):
                    self.assertEqual(("rc=0", expected + "\n"), self.shell_state(shell, setup, qore, mods))
                    # the modules are found also when the caller turned pathname expansion off
                    self.assertEqual({"a-api-2.1.qmod"}, set(self.linked()))

    def test_shell_state_restored_on_error(self):
        """The caller's IFS and pathname expansion setting are kept when the module APIs are refused"""
        mods = self.module_dir("mods", ("a-api-2.1.qmod",))
        # refused while the list is split, and before it is
        for output in ("2.1, 2.x", "2.1,,2.0", "warning: blah\n2.1"):
            qore = self.fake_qore(output)
            for shell in SHELLS:
                for setup, expected in self.STATE_CASES.items():
                    with self.subTest(output=output, shell=shell, setup=setup):
                        self.assertEqual(("rc=1", expected + "\n"), self.shell_state(shell, setup, qore, mods))
                        self.assertEqual({}, self.linked())

    def test_first_directory_wins(self):
        first = self.module_dir("first", ("xml-api-2.1.qmod",))
        second = self.module_dir("second", ("xml-api-2.1.qmod", "zip-api-2.1.qmod", "uuid-api-2.0.qmod"))
        # an empty argument (an unset prefix) and a directory that does not exist are ignored
        result = self.run_farm(self.fake_qore("2.1"), "", first, self.root / "none", second, transition="1")
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual({
            "xml-api-2.1.qmod": str(first / "xml-api-2.1.qmod"),
            "zip-api-2.1.qmod": str(second / "zip-api-2.1.qmod"),
        }, self.linked())
        # a module linked from an earlier directory is neither exposed again nor left out
        self.assertIn("-- native modules: 2 exposed, 1 left out (built for another module API): uuid-api-2.0 --",
                      result.stdout)

    def test_name_with_api_in_it(self):
        mods = self.module_dir("mods", ("my-api-tool-api-2.1.qmod", "my-api-tool-api-2.0.qmod"))
        result = self.run_farm(self.fake_qore("2.1"), mods)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual({"my-api-tool-api-2.1.qmod"}, set(self.linked()))

    def test_no_modules(self):
        # an empty directory: no match of the glob is not a failure under set -e
        mods = self.module_dir("mods", ())
        for shell in ("sh", "bash"):
            with self.subTest(shell=shell):
                result = self.run_farm(self.fake_qore("2.1"), mods, shell=shell)
                self.assertEqual(0, result.returncode, result.stderr)
                self.assertEqual({}, self.linked())
                self.assertIn("-- native modules: 0 exposed, 0 left out (built for another module API) --",
                              result.stdout)
                self.assertTrue(result.stdout.endswith("done\n"), result.stdout)

    def test_qore_fails(self):
        mods = self.module_dir("mods", ("pgsql-api-2.1.qmod",))
        # a qore that cannot run ends the script (set -e): nothing is linked
        result = self.run_farm(self.fake_qore("", rc=1), mods)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("--module-apis failed", result.stderr)
        self.assertNotIn("done", result.stdout)
        self.assertEqual({}, self.linked())

    def test_invalid_module_apis(self):
        mods = self.module_dir("mods", ("pgsql-api-2.1.qmod",))
        # an output that is not a list of <major>.<minor> items ends the script (set -e): nothing is linked
        for output in ("", "warning: blah\n2.1\n", "2.1\nwarning: blah", "Qore 3.0.0", "2.1, warning", "2", "2.",
                       ".1", "2.1.0", "2..1", "2.1,", "2.1, ", ",2.1", "2.1,,2.0", "2.1,  2.0", "2.1, 2.x"):
            with self.subTest(output=output):
                result = self.run_farm(self.fake_qore(output), mods)
                self.assertNotEqual(0, result.returncode, result.stdout)
                self.assertIn("did not give a list of module APIs", result.stderr)
                self.assertNotIn("done", result.stdout)
                self.assertEqual({}, self.linked())

    NOTICE = ("!!! native modules: QORE_CI_NATIVE_MODULE_API_TRANSITION=1: native modules of the image built only "
              "for module APIs other than 2.1, which this qore loads, so their tests would be skipped: uuid xml "
              "(uuid-api-2.0 xml-api-1.9 xml-api-2.0); this job does not test them\n")

    UNNEEDED = ("!!! native modules: QORE_CI_NATIVE_MODULE_API_TRANSITION is set but not needed, as every native "
                "module of the image has a build for module API 2.1: remove it (.gitlab-ci.yml or the pipeline's "
                "variables)\n")

    def stale_image(self):
        """Makes the modules of an image whose xml and uuid modules were built for other module APIs only, while
        pgsql has a build for 2.1 too"""
        return self.module_dir("mods", ("pgsql-api-2.0.qmod", "pgsql-api-2.1.qmod", "uuid-api-2.0.qmod",
                                        "xml-api-1.9.qmod", "xml-api-2.0.qmod", "yaml-api-2.1.qmod"))

    def test_stale_image_fails(self):
        """A module of the image without a build for the loaded module API fails the job, naming the module APIs
        and the modules; a module with such a build next to builds for other APIs does not"""
        mods = self.stale_image()
        for shell in SHELLS:
            for transition in (None, "", "0", "yes"):
                with self.subTest(shell=shell, transition=transition):
                    for f in self.farm.iterdir():
                        f.unlink()
                    result = self.run_farm(self.fake_qore("2.1"), mods, shell=shell, transition=transition)
                    self.assertNotEqual(0, result.returncode, result.stdout)
                    self.assertNotIn("done", result.stdout)
                    self.assertEqual("qore_ci_native_module_farm: native modules of the image built only for module "
                                     "APIs other than 2.1, which this qore loads, so their tests would be "
                                     "skipped: uuid xml (uuid-api-2.0 xml-api-1.9 xml-api-2.0); rebuild the image's "
                                     "native modules for module API 2.1, or set QORE_CI_NATIVE_MODULE_API_TRANSITION=1 "
                                     "in a batch that changes the module API (see ci-native-modules.sh)\n",
                                     result.stderr)
                    # the coverage is printed before the job fails
                    self.assertIn("-- native modules: 2 exposed, 4 left out (built for another module API): "
                                  "pgsql-api-2.0 uuid-api-2.0 xml-api-1.9 xml-api-2.0 --", result.stdout)

    def test_all_modules_stale(self):
        """The case of pipeline 64250: no module of the image is exposed"""
        mods = self.module_dir("mods", ("process-api-2.0.qmod", "sqlite3-api-2.0.qmod"))
        result = self.run_farm(self.fake_qore("2.1"), mods)
        self.assertNotEqual(0, result.returncode, result.stdout)
        self.assertIn("so their tests would be skipped: process sqlite3 (process-api-2.0 sqlite3-api-2.0); ",
                      result.stderr)
        self.assertEqual({}, self.linked())

    def test_api_transition(self):
        """QORE_CI_NATIVE_MODULE_API_TRANSITION=1 lets the job run, and the job names the modules that it does not
        test, at the start and in the notice after the tests"""
        mods = self.stale_image()
        for shell in SHELLS:
            with self.subTest(shell=shell):
                for f in self.farm.iterdir():
                    f.unlink()
                result = self.run_farm(self.fake_qore("2.1"), mods, shell=shell, transition="1")
                self.assertEqual(0, result.returncode, result.stderr)
                self.assertEqual("", result.stderr)
                self.assertEqual({"pgsql-api-2.1.qmod", "yaml-api-2.1.qmod"}, set(self.linked()))
                start, end = result.stdout.split("done\n")
                self.assertIn(self.NOTICE, start)
                self.assertIn(self.NOTICE, end)
                self.assertTrue(end.startswith("!!!!"), end)

    def run_farm_db(self, qore, mods, db_env, shell="sh", transition=None):
        """Runs the function as run_farm() does, with the given QORE_DB_CONNSTR* variables (and no others) exported,
        and prints the QORE_DB_CONNSTR* variables that are still set after it as "db: <name>=<value>" lines"""
        env = {k: v for k, v in os.environ.items()
               if k != "QORE_CI_NATIVE_MODULE_API_TRANSITION" and not k.startswith("QORE_DB_CONNSTR")}
        env.update(db_env)
        if transition is not None:
            env["QORE_CI_NATIVE_MODULE_API_TRANSITION"] = transition
        return subprocess.run([shell, "-c", 'set -e; . "$1"; shift; qore_ci_native_module_farm "$@"; echo done; '
                               'qore_ci_native_module_notice; env | grep "^QORE_DB_CONNSTR" | sort | sed "s/^/db: /"; '
                               'echo end',
                               shell, str(HELPER), str(qore), str(self.farm), str(mods)],
                              capture_output=True, text=True, timeout=60, env=env)

    def test_api_transition_unsets_db_of_drivers_left_out(self):
        """In QORE_CI_NATIVE_MODULE_API_TRANSITION mode, a QORE_DB_CONNSTR* variable whose DBI driver has no build
        for the loaded module API is unset and named in the notice before and after the tests; one whose driver has
        such a build, and one that is not a datasource string, stays set (the pgsql and mysql DBI drivers of the
        AOT4 batch's images, built for module API 2.3 while it loads 2.4, failed DatasourcePool.qtest in pipeline
        73546)"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "mysql-api-2.0.qmod", "mysql-api-2.1.qmod",
                                        "oracle-api-2.0.qmod", "freetds-api-2.0.qmod", "freetds-api-2.1.qmod",
                                        "firebird-api-2.0.qmod", "yaml-api-2.1.qmod"))
        db_env = {
            "QORE_DB_CONNSTR": "pgsql:u/p@db%host",
            "QORE_DB_CONNSTR_PGSQL": "pgsql:u/p@db%host:5432",
            "QORE_DB_CONNSTR_MYSQL": "mysql:u/p@db%host",
            "QORE_DB_CONNSTR_ORACLE": "oracle:u/p@db%host",
            # a suffixed variable: its driver is the datasource string's type, whatever the name says
            "QORE_DB_CONNSTR_ORACLE_SYS": "oracle:sys/p@db%host",
            # MSSQL through the freetds driver, which has a build for the loaded API: kept
            "QORE_DB_CONNSTR_MSSQL": "freetds:u/p@db%host",
            "QORE_DB_CONNSTR_FIREBIRD": "firebird:u/p@db%host",
            "QORE_DB_CONNSTR_ODD": "no driver here",
        }
        for shell in SHELLS:
            with self.subTest(shell=shell):
                for f in self.farm.iterdir():
                    f.unlink()
                result = self.run_farm_db(self.fake_qore("2.1"), mods, db_env, shell=shell, transition="1")
                self.assertEqual(0, result.returncode, result.stderr)
                self.assertEqual("", result.stderr)
                start, end = result.stdout.split("done\n")
                # exactly the variables unset, each with its driver
                db = ("; database tests not run, as their DBI driver is left out (variable unset): "
                      "QORE_DB_CONNSTR (pgsql) QORE_DB_CONNSTR_FIREBIRD (firebird) QORE_DB_CONNSTR_ORACLE (oracle) "
                      "QORE_DB_CONNSTR_ORACLE_SYS (oracle) QORE_DB_CONNSTR_PGSQL (pgsql)\n")
                self.assertIn(db, start)
                self.assertIn(db, end)
                self.assertEqual(1, start.count("database tests not run"))
                self.assertIn("firebird oracle pgsql (firebird-api-2.0 oracle-api-2.0 pgsql-api-2.0); this job does "
                              "not test them", start)
                # the variables of the drivers that have a build (mysql, freetds), and those that are not datasource
                # strings, stay, with their values
                self.assertIn("db: QORE_DB_CONNSTR_MSSQL=freetds:u/p@db%host\n"
                              "db: QORE_DB_CONNSTR_MYSQL=mysql:u/p@db%host\n"
                              "db: QORE_DB_CONNSTR_ODD=no driver here\nend\n", end)
                for var in ("QORE_DB_CONNSTR", "QORE_DB_CONNSTR_PGSQL", "QORE_DB_CONNSTR_ORACLE",
                            "QORE_DB_CONNSTR_ORACLE_SYS", "QORE_DB_CONNSTR_FIREBIRD"):
                    self.assertNotIn(f"db: {var}=", end)

    def test_api_transition_db_driver_of_another_module(self):
        """A driver served by a module of another name: jdbc is the jni module's, sybase is also served by freetds; the
        variable is unset when the serving module is left out and kept when a build of it is exposed (canoe/qore's
        review: QORE_DB_CONNSTR_FIREBIRD=jdbc:firebird:... through Jaybird).  The type is matched as it is: DBI driver
        names are case-sensitive"""
        db_env = {"QORE_DB_CONNSTR_FIREBIRD": "jdbc:firebird://host/db", "QORE_DB_CONNSTR_SYBASE": "sybase:u/p@db%host"}
        cases = (
            # (modules, variables still set, notice)
            (("jni-api-2.0.qmod", "freetds-api-2.0.qmod", "yaml-api-2.1.qmod"), "",
             "QORE_DB_CONNSTR_FIREBIRD (jdbc) QORE_DB_CONNSTR_SYBASE (sybase)"),
            (("jni-api-2.0.qmod", "jni-api-2.1.qmod", "freetds-api-2.1.qmod", "xml-api-2.0.qmod"),
             "db: QORE_DB_CONNSTR_FIREBIRD=jdbc:firebird://host/db\ndb: QORE_DB_CONNSTR_SYBASE=sybase:u/p@db%host\n",
             None),
        )
        for i, (files, kept, unset) in enumerate(cases):
            with self.subTest(case=i):
                mods = self.module_dir(f"mods{i}", files)
                for f in self.farm.iterdir():
                    f.unlink()
                result = self.run_farm_db(self.fake_qore("2.1"), mods, db_env, transition="1")
                self.assertEqual(0, result.returncode, result.stderr)
                start, end = result.stdout.split("done\n")
                self.assertTrue(end.endswith(kept + "end\n"), end)
                if unset:
                    self.assertIn("(variable unset): " + unset + "\n", start)
                    self.assertIn("(variable unset): " + unset + "\n", end)
                else:
                    self.assertNotIn("database tests not run", result.stdout)

    def test_stale_db_driver_fails_without_transition(self):
        """Outside QORE_CI_NATIVE_MODULE_API_TRANSITION mode a DBI driver without a build for the loaded module API
        still fails the job, and no QORE_DB_CONNSTR* variable is unset"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "yaml-api-2.1.qmod"))
        result = self.run_farm_db(self.fake_qore("2.1"), mods, {"QORE_DB_CONNSTR_PGSQL": "pgsql:u/p@db%host"})
        self.assertNotEqual(0, result.returncode, result.stdout)
        self.assertIn("so their tests would be skipped: pgsql (pgsql-api-2.0); ", result.stderr)
        self.assertNotIn("database tests not run", result.stdout + result.stderr)

    def test_db_env_unchanged_outside_transition(self):
        """Without QORE_CI_NATIVE_MODULE_API_TRANSITION, the QORE_DB_CONNSTR* variables and the output are exactly as
        without them (every module has a build for the loaded API)"""
        mods = self.module_dir("mods", ("pgsql-api-2.1.qmod", "mysql-api-2.1.qmod", "yaml-api-2.1.qmod"))
        db_env = {"QORE_DB_CONNSTR_PGSQL": "pgsql:u/p@db%host", "QORE_DB_CONNSTR_MYSQL": "mysql:u/p@db%host"}
        with_db = self.run_farm_db(self.fake_qore("2.1"), mods, db_env)
        for f in self.farm.iterdir():
            f.unlink()
        without = self.run_farm_db(self.fake_qore("2.1"), mods, {})
        self.assertEqual(0, with_db.returncode, with_db.stderr)
        self.assertEqual(without.stderr, with_db.stderr)
        self.assertEqual(without.stdout.replace("end\n", "db: QORE_DB_CONNSTR_MYSQL=mysql:u/p@db%host\n"
                                                "db: QORE_DB_CONNSTR_PGSQL=pgsql:u/p@db%host\nend\n"), with_db.stdout)

    def test_db_unset_keeps_exit_status(self):
        """The function returns 0 after unsetting variables in transition mode, and a command that fails after it
        still fails the script under set -e (no status is masked)"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "yaml-api-2.1.qmod"))
        env = {k: v for k, v in os.environ.items()
               if k != "QORE_CI_NATIVE_MODULE_API_TRANSITION" and not k.startswith("QORE_DB_CONNSTR")}
        env.update({"QORE_CI_NATIVE_MODULE_API_TRANSITION": "1", "QORE_DB_CONNSTR_PGSQL": "pgsql:u/p@db%host"})
        for shell in SHELLS:
            with self.subTest(shell=shell):
                for f in self.farm.iterdir():
                    f.unlink()
                result = subprocess.run([shell, "-c", 'set -e; . "$1"; shift; qore_ci_native_module_farm "$@"; '
                                         'echo "farm rc=$?"; (exit 3); echo "not reached"',
                                         shell, str(HELPER), str(self.fake_qore("2.1")), str(self.farm), str(mods)],
                                        capture_output=True, text=True, timeout=60, env=env)
                self.assertEqual(3, result.returncode, result.stdout + result.stderr)
                self.assertIn("farm rc=0\n", result.stdout)
                self.assertNotIn("not reached", result.stdout)

    def test_no_notice(self):
        """A job whose modules all have a build for the loaded API prints no notice without the override"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "pgsql-api-2.1.qmod"))
        result = self.run_farm(self.fake_qore("2.1"), mods)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertTrue(result.stdout.endswith("done\n"), result.stdout)
        self.assertNotIn("!!!", result.stdout)
        # a notice in the caller's environment is not printed
        result = subprocess.run(["sh", "-c", 'set -e; . "$1"; shift; qore_ci_native_module_farm "$@"; '
                                 'qore_ci_native_module_notice', "sh", str(HELPER), str(self.fake_qore("2.1")),
                                 str(self.farm), str(mods)], capture_output=True, text=True, timeout=60,
                                env={**{k: v for k, v in os.environ.items()
                                        if k != "QORE_CI_NATIVE_MODULE_API_TRANSITION"},
                                     "qore_ci_native_module_notice_text": "stale"})
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertNotIn("stale", result.stdout)

    def test_unneeded_override(self):
        """An override that is set while every module has a build for the loaded API is reported at the start and
        at the end of the job, so that it is not left set"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "pgsql-api-2.1.qmod"))
        for transition in ("1", "0", "yes"):
            with self.subTest(transition=transition):
                for f in self.farm.iterdir():
                    f.unlink()
                result = self.run_farm(self.fake_qore("2.1"), mods, transition=transition)
                self.assertEqual(0, result.returncode, result.stderr)
                start, end = result.stdout.split("done\n")
                self.assertIn(self.UNNEEDED, start)
                self.assertIn(self.UNNEEDED, end)

    def test_duplicate_file_named_once(self):
        """A stale file of the same name in two directories is named once"""
        first = self.module_dir("first", ("xml-api-2.0.qmod",))
        second = self.module_dir("second", ("xml-api-2.0.qmod",))
        result = self.run_farm(self.fake_qore("2.1"), first, second)
        self.assertNotEqual(0, result.returncode, result.stdout)
        self.assertIn("would be skipped: xml (xml-api-2.0); ", result.stderr)

    def test_name_prefix_of_another(self):
        """A module whose name is the start of another one's name before "-api-" (my and my-api-tool) is missing
        although the other one is exposed"""
        mods = self.module_dir("mods", ("my-api-2.0.qmod", "my-api-tool-api-2.1.qmod"))
        result = self.run_farm(self.fake_qore("2.1"), mods)
        self.assertNotEqual(0, result.returncode, result.stdout)
        self.assertIn("would be skipped: my (my-api-2.0); ", result.stderr)
        self.assertEqual({"my-api-tool-api-2.1.qmod"}, set(self.linked()))

    def test_missing_names_split_at_spaces(self):
        """The modules left out are matched to the exposed ones whatever the caller's IFS is: a module with a build
        for the loaded API next to a stale one is not missing"""
        mods = self.module_dir("mods", ("pgsql-api-2.0.qmod", "pgsql-api-2.1.qmod", "xml-api-2.0.qmod"))
        for shell in SHELLS:
            for setup in ("IFS=:;", "IFS=;", "unset IFS;", "IFS=-;"):
                with self.subTest(shell=shell, setup=setup):
                    for f in self.farm.iterdir():
                        f.unlink()
                    result = subprocess.run(
                        [shell, "-c", '. "$1"; shift; ' + setup + ' qore_ci_native_module_farm "$@"; echo "rc=$?"',
                         shell, str(HELPER), str(self.fake_qore("2.1")), str(self.farm), str(mods)],
                        capture_output=True, text=True, timeout=60,
                        env={k: v for k, v in os.environ.items() if k != "QORE_CI_NATIVE_MODULE_API_TRANSITION"})
                    self.assertTrue(result.stdout.endswith("rc=1\n"), result.stdout)
                    self.assertIn("would be skipped: xml (xml-api-2.0); ", result.stderr)

    def test_stale_shell_state_restored(self):
        """The caller's IFS and pathname expansion setting are kept when the job fails for a stale image and when
        the override lets it run"""
        mods = self.module_dir("mods", ("a-api-2.1.qmod", "b-api-2.0.qmod"))
        qore = self.fake_qore("2.1")
        for transition, rc in (("", "rc=1"), ("1", "rc=0")):
            for shell in SHELLS:
                for setup, expected in self.STATE_CASES.items():
                    with self.subTest(transition=transition, shell=shell, setup=setup):
                        setup = f"QORE_CI_NATIVE_MODULE_API_TRANSITION={transition}; {setup}"
                        self.assertEqual((rc, expected + "\n"), self.shell_state(shell, setup, qore, mods))

    @unittest.skipUnless(HAVE_QORE, f"no qore build in {BUILD_DIR}")
    def test_build_qore(self):
        apis = subprocess.run([str(BUILD_DIR / "qore"), "--module-apis"], capture_output=True, text=True,
                              timeout=60, check=True).stdout.strip()
        current = apis.split(", ")[0]
        major, minor = (int(x) for x in current.split("."))
        other = f"{major}.{minor + 1}"
        self.assertNotIn(other, apis.split(", "))
        mods = self.module_dir("mods", (f"pgsql-api-{current}.qmod", f"pgsql-api-{other}.qmod",
                                        "xml-api-1.9.qmod"))
        result = self.run_farm(BUILD_DIR / "qore", mods, transition="1")
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual({f"pgsql-api-{current}.qmod"}, set(self.linked()))
        self.assertIn(f"built for module API {other}", result.stdout)
        self.assertIn("built for module API 1.9", result.stdout)


if __name__ == "__main__":
    unittest.main()
