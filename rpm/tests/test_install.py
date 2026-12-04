# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
import importlib.util
from pathlib import Path
import re
import tempfile
import unittest

REPOSITORY = Path(__file__).resolve().parents[2]

spec = importlib.util.spec_from_file_location("finalize", Path(__file__).resolve().parents[1] / "finalize-install.py")
install = importlib.util.module_from_spec(spec)
spec.loader.exec_module(install)


# installed in the bin directory, and moved by the spec to the library directory
MOVED_BY_SPEC = {"qcc-format.stamp"}
DESTINATIONS = {"${CMAKE_INSTALL_BINDIR}": "programs", "${CMAKE_INSTALL_MANDIR}/man1": "pages"}


def install_rules(cmake):
    """Yields (kind, file names) for each install(PROGRAMS|FILES|TARGETS ...) of a CMake file into the bin or man1
    directory; ${VAR} arguments are resolved by the set(VAR ...) of the same file."""
    lists = {match.group(1): match.group(2).split()
             for match in re.finditer(r"^\s*set\((\w+)\s(.*?)\)", cmake, re.M | re.S)}
    for match in re.finditer(r"^\s*install\((PROGRAMS|FILES|TARGETS)\s(.*?)\)", cmake, re.M | re.S):
        words = match.group(2).split()
        if match.group(1) == "TARGETS":
            # install(TARGETS ... RUNTIME DESTINATION <bindir> ...): the runtime targets are programs
            if "RUNTIME" in words and words[words.index("RUNTIME") + 2] == "${CMAKE_INSTALL_BINDIR}":
                yield "programs", set(words[:words.index("RUNTIME")]) - {"libqore"}
            continue
        if "DESTINATION" not in words or words[words.index("DESTINATION") + 1] not in DESTINATIONS:
            continue
        names = set()
        for word in words[:words.index("DESTINATION")]:
            variable = re.fullmatch(r"\$\{(\w+)\}", word)
            for item in lists.get(variable.group(1), [word]) if variable else [word]:
                names.add(Path(item).name)
        yield DESTINATIONS[words[words.index("DESTINATION") + 1]], names


def installed_programs_and_man_pages():
    """The programs and man pages that cmake --install puts in the bin and man1 directories, from the rules of the
    top-level CMakeLists.txt and of the binary modules (modules/*/CMakeLists.txt)."""
    found = {"programs": set(), "pages": set()}
    for path in [REPOSITORY / "CMakeLists.txt", *sorted(REPOSITORY.glob("modules/*/CMakeLists.txt"))]:
        for kind, names in install_rules(path.read_text()):
            found[kind] |= names
    # the top-level CMakeLists.txt installs the man pages of man/ with file(GLOB ...)
    found["pages"] |= {path.name for path in (REPOSITORY / "man").glob("*.1")}
    found["pages"] = {name for name in found["pages"] if not name.startswith("${")}
    return found["programs"] - MOVED_BY_SPEC, found["pages"]


def packaged_programs_and_man_pages():
    """The programs and man pages that qore.spec-multi packages, by name or by the list of finalize-install.py."""
    spec = (REPOSITORY / "qore.spec-multi").read_text()
    programs = set(re.findall(r"^%\{_bindir\}/([^/\s*]+)$", spec, re.M)) | set(install.TOOLS)
    pages = set(re.findall(r"^%\{_mandir\}/man1/([^/\s*]+\.1)\*$", spec, re.M)) | {name + ".1" for name in install.TOOLS}
    return programs, pages


class InstallTest(unittest.TestCase):
    def test_every_installed_program_and_man_page_is_packaged(self):
        installed_programs, installed_pages = installed_programs_and_man_pages()
        packaged_programs, packaged_pages = packaged_programs_and_man_pages()
        # the parsers found the lists (a parser that finds nothing would pass trivially)
        self.assertIn("qore", installed_programs)
        self.assertIn("qdp", installed_programs)
        self.assertIn("qore.1", installed_pages)
        # the programs of the install targets and of the binary modules' own rules
        self.assertIn("qcc", installed_programs)
        self.assertIn("qklist", installed_programs)
        self.assertIn("qklist.1", installed_pages)
        self.assertNotIn("libqore", installed_programs)
        self.assertIn("qore", packaged_programs)
        self.assertIn("qore.1", packaged_pages)
        # rpmbuild fails with "Installed (but unpackaged) file(s) found" for any of these (qore#8515)
        self.assertEqual(set(), installed_programs - packaged_programs)
        self.assertEqual(set(), installed_pages - packaged_pages)

    def test_manifest_and_interpreters(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in install.TOOLS:
                for path in [root / f"usr/bin/{name}", root / f"usr/share/man/man1/{name}.1"]:
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text("#!/usr/bin/env qore\nbody\n")
            for name in install.TEMPLATES:
                path = root / f"usr/share/qore/{name}"
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("template\n")
            (root / "usr/lib64/cmake/Qore").mkdir(parents=True)
            install.finalize(root, "/usr/lib64", root)
            self.assertEqual((root / "usr/bin/qdp").read_text(), "#!/usr/bin/qore\nbody\n")
            self.assertIn("/usr/share/man/man1/qdp.1*\n", (root / "rpm-tools.files").read_text())
            self.assertEqual(len((root / "rpm-devel-extra.files").read_text().splitlines()), 11)

    def test_missing_inventory_and_invalid_libdir(self):
        with tempfile.TemporaryDirectory() as tmp:
            for libdir in ["/usr/lib64", "/../../etc"]:
                with self.assertRaises(ValueError):
                    install.finalize(tmp, libdir, tmp)
            self.assertFalse((Path(tmp) / "rpm-tools.files").exists())
