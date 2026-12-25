# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check the runtime contract emitted by the target distribution's RPM parser."""
from pathlib import Path
import os
import shutil
import subprocess
import unittest


SPEC = Path(__file__).resolve().parents[2] / "qore.spec-multi"


@unittest.skipUnless(shutil.which("rpmspec"), "requires the target RPM parser")
class SpecMetadataTest(unittest.TestCase):
    def requirements(self):
        output = subprocess.check_output([
            "rpmspec", "-q", "--qf",
            "PACKAGE %{NAME}\n[%{REQUIRENAME} %{REQUIREFLAGS:depflags} %{REQUIREVERSION}\n]",
            str(SPEC)], text=True)
        packages = {}
        current = None
        for line in output.splitlines():
            if line.startswith("PACKAGE "):
                current = packages.setdefault(line.removeprefix("PACKAGE "), set())
            else:
                self.assertIsNotNone(current)
                current.add(line.strip())
        return packages

    def test_runtime_versions_are_enforced_without_development_packages(self):
        suse = subprocess.check_output(["rpm", "--eval", "%{?suse_version}"], text=True).strip()
        fedora = subprocess.check_output(["rpm", "--eval", "%{?fedora}"], text=True).strip()
        isa = subprocess.check_output(["rpm", "--eval", "%{?_isa}"], text=True).strip()
        self.assertTrue(isa.startswith("("), "native architecture capability is required")
        packages = self.requirements()
        runtime = packages["libqore20" if suse else "libqore"]
        expected = {
            "libnghttp2-14" if suse else "libnghttp2": "1.70.0",
            "libngtcp2-16" if suse else "ngtcp2": "1.25.0",
            "libngtcp2_crypto_ossl0" if suse else "ngtcp2-crypto-ossl": "1.25.0",
            "libnghttp3-9" if suse else "libnghttp3": "1.18.0",
            "libcares2" if suse else "c-ares": "1.34.9",
        }
        for name, version in expected.items():
            self.assertIn(f"{name}{isa} >= {version}", runtime)
        # the former patched-backport capability is retired: a plain minimum version is required
        self.assertFalse(any("qore-query-lifecycle-fixes" in value for value in runtime), runtime)
        converters = "glibc-gconv-modules-extra" if suse else "glibc-gconv-extra"
        self.assertIn(f"{converters}{isa}", runtime)
        parser = "libtree-sitter0_26" if suse else ("libtree-sitter" if fedora else "tree-sitter")
        self.assertIn(f"{parser}{isa} >= 0.26.13", packages["qore-stdlib"])
        for name in ("qore", "libqore20" if suse else "libqore", "qore-stdlib"):
            self.assertFalse(any("-devel" in value or "pkgconfig(" in value
                                 for value in packages[name]), name)
        self.assertIn("python3 >= 3.11", packages["qore-rpm-macros"])

    @unittest.skipUnless(os.environ.get("QORE_RPM_VERIFY_INSTALLED_DEPS") == "1",
                         "requires the target build dependency image")
    def test_parser_requirement_is_provided_by_installed_runtime(self):
        # Query the actual target RPM database, not a second spelling table.
        # Fedora's library package differs from the Enterprise Linux backport.
        requirements = [value for value in self.requirements()["qore-stdlib"]
                        if "tree-sitter" in value]
        self.assertEqual(1, len(requirements))
        capability, operator, minimum = requirements[0].split()
        self.assertEqual(">=", operator)
        result = subprocess.run(["rpm", "-q", "--whatprovides", capability,
                                 "--qf", "%{NAME}\n[%{PROVIDENAME} %{PROVIDEVERSION}\n]"],
                                capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertNotIn("-devel", result.stdout)
        versions = [line.split()[1] for line in result.stdout.splitlines()
                    if line.startswith(capability + " ")]
        self.assertEqual(1, len(versions), result.stdout)
        for value in (versions[0], minimum):
            self.assertRegex(value, r"^[A-Za-z0-9._+~:^\-]+$")
        # --whatprovides resolves names only; RPM's version expression performs
        # the EVR comparison using the same semantics as its dependency solver.
        expression = '%{expr:v"' + versions[0] + '" >= v"' + minimum + '"}'
        self.assertEqual("1", subprocess.check_output(
            ["rpm", "--eval", expression], text=True).strip())

    def test_debugedit_minimum_except_on_suse(self):
        # debugedit 5.0 stops at LLVM's indexed DWARF 5 forms; SUSE ships 5.0, where AOT modules need no rewriting
        for defines, required in (([], True), (["--define", "suse_version 1600"], False),
                                  (["--undefine", "suse_version"], True)):
            with self.subTest(defines=defines):
                requirements = set(subprocess.check_output(
                    ["rpmspec", *defines, "-q", "--buildrequires", str(SPEC)], text=True).splitlines())
                suse = subprocess.check_output(["rpm", *defines, "--eval", "%{?suse_version}"], text=True).strip()
                self.assertEqual(required and not suse, "debugedit >= 5.1" in requirements)
                self.assertFalse(any(r.startswith("debugedit") and r != "debugedit >= 5.1" for r in requirements))

    def test_fedora_postprocessor_fixes_are_build_dependencies_only(self):
        fedora = subprocess.check_output(["rpm", "--eval", "%{?fedora}"], text=True).strip()
        fixes = {"add-determinism(qore-tempfile-fix) = 1",
                 "linkdupes(qore-bounded-descriptors) = 1"}
        for options in ([], ["--without", "docs", "--without", "tests"]):
            requirements = set(subprocess.check_output(
                ["rpmspec", *options, "-q", "--buildrequires", str(SPEC)],
                text=True).splitlines())
            self.assertEqual(fixes if fedora else set(), fixes & requirements)
        for requirements in self.requirements().values():
            self.assertTrue(fixes.isdisjoint(requirements))
        if fedora and os.environ.get("QORE_RPM_VERIFY_INSTALLED_DEPS") == "1":
            for fix in fixes:
                # RPM's database lookup accepts a capability name, not a
                # version expression. Verify the provider's EVR separately.
                capability = fix.split()[0]
                result = subprocess.run([
                    "rpm", "-q", "--whatprovides", capability, "--qf",
                    "[%{PROVIDENAME} = %{PROVIDEVERSION}\n]"],
                    capture_output=True, text=True)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertIn(fix, result.stdout.splitlines())

    def test_disabling_docs_and_checks_does_not_disable_onnx(self):
        output = subprocess.check_output([
            "rpmspec", "--without", "docs", "--without", "tests", "-P", str(SPEC)], text=True)
        self.assertIn("-DCMAKE_DISABLE_FIND_PACKAGE_Doxygen=ON", output)
        self.assertNotIn("%files doc", output)
        self.assertNotIn("./run_tests.sh", output)
        self.assertIn("-DQORE_WITH_ONNXRUNTIME=ON", output)
        self.assertIn("-DQORE_REQUIRE_ONNXRUNTIME=ON", output)
        self.assertIn("-DCMAKE_DISABLE_FIND_PACKAGE_CUDAToolkit=ON", output)

    @unittest.skipUnless(os.environ.get("QORE_RPM_VERIFY_INSTALLED_DEPS") == "1",
                         "requires the target build dependency image")
    def test_llvm_sdk_dependency_selects_the_compiled_header_major(self):
        import tempfile
        suse = subprocess.check_output(["rpm", "--eval", "%{?suse_version}"], text=True).strip()
        rhel = subprocess.check_output(["rpm", "--eval", "%{?rhel}"], text=True).strip()
        major = 19 if suse else (21 if rhel and rhel != "10" else 22)
        isa = subprocess.check_output(["rpm", "--eval", "%{?_isa}"], text=True).strip()
        name = f"llvm{major}-devel" if suse else "llvm-devel"
        build = set(subprocess.check_output([
            "rpmspec", "-q", "--buildrequires", str(SPEC)], text=True).splitlines())
        sdk = self.requirements()["qore-devel"]
        if suse:
            self.assertIn(name, build)
            self.assertIn(name + isa, sdk)
            self.assertFalse(any(value.startswith("llvm-devel") for value in build | sdk))
        else:
            for operator, version in [(">=", major), ("<", major + 1)]:
                self.assertIn(f"{name} {operator} {version}", build)
                self.assertIn(f"{name}{isa} {operator} {version}", sdk)
        with tempfile.TemporaryDirectory() as directory:
            spec = Path(directory) / "probe.spec"
            for dependency, valid in [(f"{name} >= {major}", True),
                                      (f"{name} < {major}", False)]:
                spec.write_text("Name: qore-llvm-dependency-probe\nVersion: 1\nRelease: 1\n"
                                "Summary: LLVM SDK dependency probe\nLicense: MIT\n"
                                f"BuildRequires: {dependency}\n"
                                "%description\nLLVM SDK dependency probe.\n%prep\n:\n%files\n"
                                "%changelog\n* Sat Oct 03 2026 Qore <info@qore.org> - 1-1\n"
                                "- Verify matching LLVM development headers.\n")
                result = subprocess.run([
                    "rpmbuild", "-bp", "--define", f"_topdir {directory}",
                    "--define", "_buildhost qore-rpm-builder", str(spec)],
                    capture_output=True, text=True)
                if valid:
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertNotIn("warning:", result.stderr.lower())
                else:
                    self.assertNotEqual(0, result.returncode)
                    self.assertIn("Failed build dependencies", result.stderr)
            include = subprocess.check_output(["llvm-config", "--includedir"], text=True).strip()
            source = ("#include <llvm/Config/llvm-config.h>\n"
                      f"static_assert(LLVM_VERSION_MAJOR == {major}, \"LLVM SDK mismatch\");\n")
            result = subprocess.run(["c++", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                                     "-I" + include, "-x", "c++", "-"],
                                    input=source, capture_output=True, text=True)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def test_snapshot_compatibility_does_not_obsolete_itself(self):
        # Source preparation substitutes a snapshot version before rpmbuild.
        import tempfile
        with tempfile.TemporaryDirectory() as directory:
            snapshot = Path(directory) / "qore.spec"
            snapshot.write_text(SPEC.read_text().replace("Version: 3.0.0\n",
                                                        "Version: 3.0.0~git20261001.11\n"))
            output = subprocess.check_output([
                "rpmspec", "-q", "--qf", "[%{OBSOLETENAME} %{OBSOLETEFLAGS:depflags} %{OBSOLETEVERSION}\n]",
                str(snapshot)], text=True)
            for module in ("linenoise", "yaml"):
                self.assertIn(f"qore-{module}-module < 3.0.0~git20261001.11", output.splitlines())

    @unittest.skipUnless(os.environ.get("QORE_RPM_VERIFY_INSTALLED_DEPS") == "1",
                         "requires the target build dependency image")
    def test_mongodb_dependency_accepts_the_installed_driver_api(self):
        import tempfile
        requirements = subprocess.check_output([
            "rpmspec", "-q", "--buildrequires", str(SPEC)], text=True).splitlines()
        dependency, = [value for value in requirements if 'pkgconfig(' in value and 'mongoc' in value]
        # Exercise RPM's dependency solver against real SDKs carrying either
        # the 1.x or 2.x driver. Also prove the negative case cannot pass.
        with tempfile.TemporaryDirectory() as directory:
            spec = Path(directory) / 'probe.spec'
            def prepare(requirement):
                spec.write_text('Name: qore-mongodb-dependency-probe\nVersion: 1\nRelease: 1\n'
                                'Summary: Dependency solver probe\nLicense: MIT\n'
                                f'BuildRequires: {requirement}\n'
                                '%description\nDependency solver probe.\n%prep\n:\n%files\n'
                                '%changelog\n* Thu Oct 01 2026 Qore <info@qore.org> - 1-1\n'
                                '- Exercise native dependency resolution.\n')
                return subprocess.run(['rpmbuild', '-bp', '--define', f'_topdir {directory}',
                                       '--define', '_buildhost qore-rpm-builder', str(spec)],
                                      capture_output=True, text=True)
            result = prepare(dependency)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertNotIn('warning:', result.stderr.lower())
            result = prepare('(pkgconfig(qore-missing-mongoc2) or pkgconfig(qore-missing-mongoc1))')
            self.assertNotEqual(0, result.returncode)
            self.assertIn('Failed build dependencies', result.stderr)

    @unittest.skipUnless(os.environ.get("QORE_RPM_VERIFY_INSTALLED_DEPS") == "1",
                         "requires the target build dependency image")
    def test_documentation_deduplicator_has_a_resolvable_package_requirement(self):
        provider = subprocess.check_output([
            "rpm", "-qf", "/usr/bin/hardlink", "--qf", "%{NAME}"], text=True)
        requirements = subprocess.check_output([
            "rpmspec", "-q", "--buildrequires", str(SPEC)], text=True).splitlines()
        self.assertIn(provider, requirements)
        self.assertNotIn("/usr/bin/hardlink", requirements)
        without_docs = subprocess.check_output([
            "rpmspec", "--without", "docs", "-q", "--buildrequires", str(SPEC)],
            text=True).splitlines()
        self.assertNotIn(provider, without_docs)

    def test_runtime_api_metadata_is_packaged_in_stdlib(self):
        for defines in ([], ["--define", "fedora 42"], ["--define", "suse_version 1600"], ["--define", "rhel 10"]):
            with self.subTest(defines=defines):
                expanded = subprocess.check_output(["rpmspec", *defines, "-P", str(SPEC)], text=True)
                sections = {}
                current = None
                for line in expanded.splitlines():
                    if line.startswith("%files"):
                        current = sections.setdefault(line.strip(), [])
                    elif line.startswith("%") and not line.startswith(("%dir ", "%license ", "%doc ", "%attr", "%config", "%ghost")):
                        current = None
                    elif current is not None and line.strip() and not line.strip().startswith("#"):
                        current.append(line.strip())
                stdlib_files = sections.get("%files stdlib", [])
                devel_key = next((k for k in sections if k.startswith("%files devel")), None)
                self.assertIsNotNone(devel_key, f"missing %files devel section in {list(sections)}")
                devel_files = sections[devel_key]
                self.assertIn("/usr/share/qore/metadata/", stdlib_files)
                self.assertNotIn("%dir /usr/share/qore/metadata", stdlib_files)
                self.assertFalse(
                    any("qore/metadata" in entry for entry in devel_files),
                    f"qore-devel must not package runtime metadata: {devel_files}",
                )
                conflicts_out = subprocess.check_output([
                    "rpmspec", *defines, "-q", "--qf",
                    "PACKAGE %{NAME}\n[%{CONFLICTNAME} %{CONFLICTFLAGS:depflags} %{CONFLICTVERSION}\n]",
                    str(SPEC)], text=True)
                conflicts = {}
                pkg = None
                for line in conflicts_out.splitlines():
                    if line.startswith("PACKAGE "):
                        pkg = conflicts.setdefault(line.removeprefix("PACKAGE "), set())
                    elif pkg is not None and line.strip():
                        pkg.add(line.strip())
                version_release = subprocess.check_output([
                    "rpmspec", *defines, "-q", "--qf", "%{VERSION}-%{RELEASE}\n", str(SPEC)],
                    text=True).splitlines()[0].strip()
                self.assertIn(f"qore-devel < {version_release}", conflicts.get("qore-stdlib", set()))
        runtime_test = (SPEC.parent / "rpm/tests-installed/runtime").read_text()
        self.assertIn("/usr/share/qore/metadata", runtime_test)
        self.assertIn("QppDocIndex::buildFromDirectory", runtime_test)

    def test_ca_certificates_in_build_requires(self):
        for defines, expected in (
            (["--undefine", "suse_version", "--undefine", "rhel", "--define", "fedora 44"], "ca-certificates"),
            (["--undefine", "suse_version", "--undefine", "fedora", "--define", "rhel 10"], "ca-certificates"),
            (["--undefine", "fedora", "--undefine", "rhel", "--define", "suse_version 1600"],
             "ca-certificates-mozilla"),
        ):
            with self.subTest(defines=defines):
                requirements = subprocess.check_output(
                    ["rpmspec", *defines, "-q", "--buildrequires", str(SPEC)], text=True
                ).splitlines()
                self.assertIn(expected, requirements)
        for alias in ("qore.spec-fedora", "qore.spec-opensuse"):
            self.assertEqual(SPEC.resolve(), (SPEC.parent / alias).resolve())


if __name__ == "__main__":
    unittest.main()
