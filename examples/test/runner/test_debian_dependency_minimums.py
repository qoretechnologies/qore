#!/usr/bin/env python3
"""The Debian packaging requires the versions of the backported libraries that Qore's CMake build requires.

cmake/third-party-sources.cmake pins the minimum version of each library that Qore downloads when the system has
none, and a package build (QORE_REQUIRE_SYSTEM_DEPENDENCIES=ON) fails without a system library of that version.
debian/control must therefore require at least that version, and the backport recipes in
debian/backports/sources.json must supply it for every target; otherwise the Qore package does not build.  The
preparation tool must also find every Qore file it uses: raising the c-ares minimum to 1.34.9 removed the patcher
that the c-ares recipe still ran.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import json
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

# CMake third-party source name -> (backport source package, Build-Depends packages)
LIBRARIES = {
    "c-ares": ("c-ares", ["libc-ares-dev"]),
    "nghttp2": ("nghttp2", ["libnghttp2-dev"]),
    "ngtcp2": ("ngtcp2", ["libngtcp2-dev", "libngtcp2-crypto-ossl-dev"]),
    "nghttp3": ("nghttp3", ["libnghttp3-dev"]),
    "tree-sitter": ("qore-tree-sitter", ["libtree-sitter-dev"]),
}


def version_key(version):
    """The numeric components of an upstream version (no epoch or Debian revision)."""
    return tuple(int(part) for part in re.findall(r"\d+", version))


def cmake_minimums():
    text = (ROOT / "cmake/third-party-sources.cmake").read_text()
    return dict(re.findall(r"(?m)^qore_third_party_source\(([\w-]+) ([\d.]+)", text))


def control_minimums():
    text = (ROOT / "debian/control").read_text()
    result = {}
    for name, version in re.findall(r"([a-z0-9][a-z0-9.+-]+) \(>= ([^)]+)\)", text):
        result.setdefault(name, []).append(version)
    return result


def recipe_targets():
    """(target name, packages) for the default target and every other target, with inherited fields."""
    sources = json.loads((ROOT / "debian/backports/sources.json").read_text())
    base = sources["packages"]
    yield sources["distribution"], base
    for name, target in sources.get("targets", {}).items():
        if name == sources["distribution"]:
            continue
        merged = {package: dict(fields) for package, fields in base.items()}
        for package, fields in target.get("packages", {}).items():
            merged.setdefault(package, {}).update(fields)
        yield name, merged


class DebianDependencyMinimumsTest(unittest.TestCase):
    def test_cmake_pins_every_library(self):
        minimums = cmake_minimums()
        for library in LIBRARIES:
            self.assertIn(library, minimums, f"{library} is not pinned in cmake/third-party-sources.cmake")

    def test_control_requires_cmake_minimum(self):
        minimums = cmake_minimums()
        control = control_minimums()
        for library, (_, packages) in LIBRARIES.items():
            for package in packages:
                self.assertIn(package, control, f"debian/control does not require a version of {package}")
                for version in control[package]:
                    self.assertGreaterEqual(
                        version_key(version), version_key(minimums[library]),
                        f"debian/control requires {package} (>= {version}), but CMake requires "
                        f"{library} >= {minimums[library]}")

    def test_readme_lists_cmake_minimum(self):
        minimums = cmake_minimums()
        text = (ROOT / "debian/README.source").read_text()
        for library in LIBRARIES:
            match = re.search(rf"(?m)^  {re.escape(library)}\b[^\n]*>= ([\d.]+)$", text)
            self.assertIsNotNone(match, f"debian/README.source does not list {library}")
            self.assertGreaterEqual(version_key(match.group(1)), version_key(minimums[library]),
                                    f"debian/README.source lists {library} >= {match.group(1)}, "
                                    f"but CMake requires {minimums[library]}")

    def test_backports_supply_cmake_minimum(self):
        minimums = cmake_minimums()
        for target, packages in recipe_targets():
            for library, (source, _) in LIBRARIES.items():
                with self.subTest(target=target, library=library):
                    self.assertIn(source, packages, f"the {target} backports have no {source} recipe")
                    version = packages[source]["upstream_version"]
                    self.assertGreaterEqual(
                        version_key(version), version_key(minimums[library]),
                        f"the {target} {source} backport is {version}, but CMake requires "
                        f"{library} >= {minimums[library]}")

    def test_backport_patches_exist(self):
        for target, packages in recipe_targets():
            for source, fields in packages.items():
                for patch in fields.get("extra_patches", []):
                    self.assertTrue((ROOT / "debian/backports" / patch).is_file(),
                                    f"the {target} {source} recipe names a missing patch: {patch}")

    def test_preparation_tool_files_exist(self):
        text = (ROOT / "tools/prepare-debian-backports.py").read_text()
        paths = re.findall(r'ROOT / "([^"]+)"', text)
        self.assertTrue(paths, "the preparation tool names no files of the Qore tree")
        for path in paths:
            self.assertTrue((ROOT / path).exists(), f"tools/prepare-debian-backports.py uses a missing file: {path}")

    def test_version_key(self):
        self.assertLess(version_key("1.34.8"), version_key("1.34.9"))
        self.assertLess(version_key("1.34.9"), version_key("1.35.0"))
        self.assertGreater(version_key("0.26.13"), version_key("0.26.9"))


if __name__ == "__main__":
    unittest.main()
