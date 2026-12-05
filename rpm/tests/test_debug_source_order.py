# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Build real RPMs whose Qore debug sources are found both by find-debuginfo and by install-aot-sources.py.

find-debuginfo copies the sources that debugedit finds in the DWARF with cpio, which does not replace a file that is
already there: install-aot-sources.py must therefore install the Qore sources after it, in the core spec as well as
with the RPM macros of the SDK.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


REPOSITORY = Path(__file__).resolve().parents[2]
RPM = REPOSITORY / "rpm"

BODY = """Name: qore-source-order-test
Version: 1
Release: 1
Summary: Debug-source installation order regression
License: MIT
%description
Verify automatic and supplemental Qore source installation.
{hook}
%prep
%setup -q -c -T
mkdir qlib
cp %{{_sourcedir}}/Referenced.qm %{{_sourcedir}}/Unreferenced.qm qlib/
cp %{{_sourcedir}}/probe.c .
%build
cc {cflags} -O0 -o probe probe.c
%install
install -D -m755 probe %{{buildroot}}%{{_bindir}}/qore-source-order-test
%qore_install_aot_sources qlib
%check
cmp qlib/Referenced.qm %{{buildroot}}%{{qore_debug_source_dir}}/qlib/Referenced.qm
cmp qlib/Unreferenced.qm %{{buildroot}}%{{qore_debug_source_dir}}/qlib/Unreferenced.qm
test ! -e %{{buildroot}}/.qore-aot-sources.queue
%files
%{{_bindir}}/qore-source-order-test
%changelog
* Thu Dec 03 2026 Qore Technologies <info@qoretechnologies.com> - 1-1
- Exercise debug-source ordering.
"""


def core_hook():
    """The block of the core spec that bootstraps the RPM macros of the SDK, with the helpers of this tree."""
    core = (REPOSITORY / "qore.spec-multi").read_text()
    begin = core.index("%global qore_rpm_helper ")
    end = core.index("\n%if 0%{?suse_version}", begin)
    hook = core[begin:end]
    for helper in ("preserve-aot-metadata.py", "install-aot-sources.py", "qore_aot_identity.py"):
        hook = hook.replace("rpm/" + helper, str(RPM / helper))
    return hook


def sdk_hook(enable_post):
    """The RPM macros of the SDK, as a module spec uses them, with the helpers of this tree."""
    hook = f"""%{{load:{RPM}/macros.qore}}
%global qore_rpm_helper {RPM}/preserve-aot-metadata.py
%global qore_aot_sources_helper {RPM}/install-aot-sources.py
%global qore_aot_identity_helper {RPM}/qore_aot_identity.py
"""
    return hook + ("%{?qore_enable_aot_post}\n" if enable_post else "")


@unittest.skipUnless(shutil.which("rpmbuild") and shutil.which("rpm"), "rpmbuild is not available")
class DebugSourceOrderTest(unittest.TestCase):
    def build(self, hook, referenced=True, cflags="-g"):
        """Build the fixture with the given hook and check that its Qore sources are installed and packaged.

        referenced: the probe's DWARF refers to Referenced.qm, so find-debuginfo copies it
        cflags: the probe's compiler options; without -g, find-debuginfo finds no source at all
        """
        temporary = tempfile.TemporaryDirectory(prefix="qore-debug-source-order-")
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        for directory in ("BUILD", "BUILDROOT", "RPMS", "SOURCES", "SPECS", "SRPMS"):
            (root / directory).mkdir()
        sources = root / "SOURCES"
        # probe.c refers to Referenced.qm in its DWARF, so find-debuginfo copies it; nothing refers to
        # Unreferenced.qm, which only install-aot-sources.py installs
        (sources / "Referenced.qm").write_text("%modern\nint answer = 42;\n")
        (sources / "Unreferenced.qm").write_text("%modern\nconst Answer = 42;\n")
        line = '#line 2 "qlib/Referenced.qm"\n' if referenced else ""
        (sources / "probe.c").write_text(line + "int main(void) { return 0; }\n")
        spec = root / "SPECS/source-order.spec"
        spec.write_text(BODY.format(hook=hook, cflags=cflags))
        env = os.environ.copy()
        for variable in ("LD_PRELOAD", "LD_LIBRARY_PATH"):
            env.pop(variable, None)
        result = subprocess.run([
            "rpmbuild", "-ba", "--define", "_topdir " + str(root),
            "--define", "_smp_build_ncpus 1",
            "--define", "_buildhost localhost", str(spec),
        ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
        self.assertEqual(0, result.returncode, result.stdout)
        self.assertNotRegex(result.stdout, r"(?im)(warning:|error:|cpio:)")
        # the sources are in the -debugsource package, or in the -debuginfo package where a distribution does not
        # split them off; the %check section of the fixture has already compared them with the originals
        packages = sorted((root / "RPMS").rglob("*.rpm"))
        self.assertTrue(packages, result.stdout)
        listing = "".join(subprocess.check_output(["rpm", "-qlp", str(package)], text=True, env=env)
                          for package in packages)
        self.assertNotIn(".qore-aot-sources.queue", listing)
        for filename in ("Referenced.qm", "Unreferenced.qm"):
            self.assertRegex(listing, r"(?m)^/usr/src/debug/.+/qlib/" + re.escape(filename) + r"$", result.stdout)
        return result.stdout

    def test_core_spec_installs_sources_after_find_debuginfo(self):
        output = self.build(core_hook())
        # the sources are queued in %install and installed by the post-install wrapper
        self.assertRegex(output, r"install-aot-sources\.py --queue ")
        self.assertRegex(output, r"install-aot-sources\.py --run-queue ")

    def test_sdk_macros_install_sources_after_find_debuginfo(self):
        output = self.build(sdk_hook(True))
        self.assertRegex(output, r"install-aot-sources\.py --queue ")
        self.assertRegex(output, r"install-aot-sources\.py --run-queue ")

    def test_sdk_macros_without_post_wrapper_install_sources_in_install(self):
        # without the wrapper nothing runs a queue, so the sources are installed in %install as before; the probe's
        # DWARF refers to no Qore source here, as find-debuginfo would not replace one installed before it
        output = self.build(sdk_hook(False), referenced=False)
        self.assertNotRegex(output, r"--queue|--run-queue")

    def test_sdk_macros_without_dwarf_sources_package_queued_sources(self):
        # find-debuginfo finds no source, so the debug-source directory must exist before it lists the directories
        # to package, or the sources installed after it are not packaged
        output = self.build(sdk_hook(True), referenced=False, cflags="-g0")
        self.assertRegex(output, r"install-aot-sources\.py --queue ")
        self.assertRegex(output, r"install-aot-sources\.py --run-queue ")

    def test_core_spec_without_dwarf_sources_packages_queued_sources(self):
        output = self.build(core_hook(), referenced=False, cflags="-g0")
        self.assertRegex(output, r"install-aot-sources\.py --run-queue ")

    def test_replaced_post_install_hook_installs_sources_in_install(self):
        # a spec that replaces the post-install hook after enabling the wrapper has nothing to run a queue: the
        # macro must then install the sources at once instead of leaving them in an unpackaged queue file
        # (here with RPM's own hook, which runs find-debuginfo; the probe's DWARF refers to no Qore source, as
        # find-debuginfo does not replace one installed before it)
        hook = sdk_hook(True) + ("%define __spec_install_post %{?__debug_package:%{__debug_install_post}}\\\n"
                                 "%{__arch_install_post}\\\n%{__os_install_post}\n")
        output = self.build(hook, referenced=False)
        self.assertNotRegex(output, r"--queue|--run-queue")


if __name__ == "__main__":
    unittest.main()
