#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Exercise build-time source identity with real Git repositories and archives."""
import io
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
# what git archive expands in .git-archive-revision (export-subst)
ARCHIVE_PLACEHOLDER = "$Format:%H$"


def extract_archive(bundle, target):
    """Extract a test-generated archive without letting it write outside target.

    tarfile's extraction filters (Python 3.12, backported to 3.8.17, 3.9.17, 3.10.12 and 3.11.4) do this check;
    older versions take no filter argument, so the members are checked here before extracting them.
    """
    if hasattr(tarfile, "data_filter"):
        bundle.extractall(target, filter="data")
        return
    for member in bundle.getmembers():
        path = Path(member.name)
        if path.is_absolute() or ".." in path.parts:
            raise ValueError(f"archive member {member.name!r} leaves the extraction directory")
        if not (member.isfile() or member.isdir()):
            raise ValueError(f"archive member {member.name!r} is not a regular file or directory")
    bundle.extractall(target)


def archive_revision_template(path):
    """Returns the .git-archive-revision text that git archive expands, from the file at path.

    The file of this source tree is already expanded when the tree was extracted from a git archive (as in a
    package build): its revision line is put back to the placeholder, so that the fixtures are archived and read as
    a working tree's file is.
    """
    lines = path.read_text().splitlines(keepends=True)
    # the lines that cmake/UpdateGitRevision.cmake reads as the revision: file(STRINGS ... REGEX "^[^#].+")
    revisions = [index for index, line in enumerate(lines) if re.match(r"[^#\n].", line.rstrip("\n"))]
    if len(revisions) != 1:
        raise ValueError(f"{path}: expected one revision line, found {len(revisions)}")
    lines[revisions[0]] = ARCHIVE_PLACEHOLDER + "\n"
    return "".join(lines)


class ArchiveRevisionTemplateTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-archive-template-")
        self.addCleanup(temporary.cleanup)
        self.path = Path(temporary.name) / ".git-archive-revision"

    def template(self, text):
        self.path.write_text(text)
        return archive_revision_template(self.path)

    def test_source_tree_template_is_unexpanded(self):
        text = (ROOT / ".git-archive-revision").read_text()
        template = archive_revision_template(ROOT / ".git-archive-revision")
        self.assertIn(ARCHIVE_PLACEHOLDER + "\n", template)
        # comments are kept, only the revision line may differ
        self.assertEqual([line for line in text.splitlines() if line.startswith("#")],
                         [line for line in template.splitlines() if line.startswith("#")])

    def test_expanded_revision_is_put_back_to_the_placeholder(self):
        revision = "6c72325edb25775c619a0f8f55d9b093e6856e88"
        self.assertEqual("# comment\n" + ARCHIVE_PLACEHOLDER + "\n", self.template(f"# comment\n{revision}\n"))

    def test_placeholder_is_kept(self):
        text = "# comment\n" + ARCHIVE_PLACEHOLDER + "\n"
        self.assertEqual(text, self.template(text))

    def test_invalid_revision_lines_are_rejected(self):
        for text in ("# comment only\n", "# comment\nabc\ndef\n", "# comment\nx\n", "# comment\n  \nabc\n"):
            with self.subTest(text=text), self.assertRaisesRegex(ValueError, "expected one revision line"):
                self.template(text)


class GitRevisionTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-source-revision-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def command(self, *args, cwd=None, success=True):
        result = subprocess.run(list(map(str, args)), cwd=cwd, capture_output=True, text=True, timeout=60)
        if success:
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertNotRegex(result.stdout + result.stderr, r"(?im)\bwarning\b|^fatal:")
        else:
            self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        return result

    def git(self, source, *args):
        return self.command("git", "-c", "user.name=Qore build test", "-c", "user.email=build-test@invalid",
                            "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null", *args,
                            cwd=source).stdout.strip()

    def source(self, name, git=True, archive_revision=ROOT / ".git-archive-revision"):
        """Makes a source tree of the build-time revision files; archive_revision is the .git-archive-revision it is
        made from, which an extracted archive has expanded."""
        source = self.root / name
        (source / "cmake").mkdir(parents=True)
        for name in (".gitattributes", "cmake/UpdateGitRevision.cmake", "cmake/QoreMacrosIntern.cmake"):
            shutil.copyfile(ROOT / name, source / name)
        (source / ".git-archive-revision").write_text(archive_revision_template(archive_revision))
        (source / "CMakeLists.txt").write_text('cmake_minimum_required(VERSION 3.14)\n'
            'project(SourceRevision NONE)\ninclude(cmake/QoreMacrosIntern.cmake)\ncreate_git_revision()\n')
        if git:
            self.git(source, "init", "-q", "-b", "main")
            self.git(source, "add", ".")
            self.git(source, "commit", "-q", "-m", "fixture")
        return source

    def update(self, source, output=None, success=True, *extra):
        output = output or source / "result with spaces.h"
        result = self.command(CMAKE, f"-DSOURCE_DIR={source}", f"-DOUTPUT_FILE={output}", *extra,
                              "-P", ROOT / "cmake/UpdateGitRevision.cmake", success=success)
        return output, result

    def header(self, output, revision):
        self.assertEqual(f'#define BUILD "{revision}"\n', output.read_text())

    def test_configure_and_build_follow_head_without_rewriting_unchanged_header(self):
        source = self.source("checkout [with]+ spaces")
        build = self.root / "build with spaces"
        self.command(CMAKE, "-S", source, "-B", build)
        output = build / "include/qore/intern/git-revision.h"
        self.header(output, self.git(source, "rev-parse", "HEAD"))
        os.utime(output, ns=(1_000_000_000, 1_000_000_000))
        self.command(CMAKE, "--build", build)
        self.assertEqual(1_000_000_000, output.stat().st_mtime_ns)
        (source / "changed.txt").write_text("next source revision\n")
        self.git(source, "add", "changed.txt")
        self.git(source, "commit", "-q", "-m", "next")
        self.command(CMAKE, "--build", build)
        self.header(output, self.git(source, "rev-parse", "HEAD"))

    def test_one_build_updates_the_compiled_revision(self):
        # The header can already be current when the executable still reports the previous HEAD (#9121).
        for generator, tool in (("Ninja", "ninja"), ("Unix Makefiles", "make")):
            if not shutil.which(tool):
                continue
            with self.subTest(generator=generator):
                source = self.source("source " + generator)
                build = self.root / ("build " + generator)
                shutil.copyfile(ROOT / "lib/qore_git_revision.cpp", source / "revision.cpp")
                (source / "main.cpp").write_text(
                    '#include <cstdio>\nextern "C" const char* qore_git_hash;\n'
                    'int main() { std::puts(qore_git_hash); }\n')
                with (source / "CMakeLists.txt").open("a") as f:
                    f.write('enable_language(CXX)\nadd_executable(version main.cpp revision.cpp)\n'
                            'target_include_directories(version PRIVATE "${CMAKE_BINARY_DIR}/include")\n'
                            'add_dependencies(version UpdateGitRevision)\n')
                self.command(CMAKE, "-S", source, "-B", build, "-G", generator)
                version = build / "version"
                for step in range(2):
                    if step:
                        self.git(source, "commit", "-q", "--allow-empty", "-m", "advance HEAD")
                    self.command(CMAKE, "--build", build, "--target", "version")
                    self.assertEqual(self.git(source, "rev-parse", "HEAD"), self.command(version).stdout.strip())
                stamp = version.stat().st_mtime_ns
                self.command(CMAKE, "--build", build, "--target", "version")
                self.assertEqual(stamp, version.stat().st_mtime_ns)

    def test_linked_worktree_uses_its_own_head(self):
        source = self.source("repository")
        original = self.git(source, "rev-parse", "HEAD")
        linked = self.root / "linked worktree"
        self.git(source, "worktree", "add", "--quiet", "--detach", linked, original)
        self.assertTrue((linked / ".git").is_file())
        (source / "new.txt").write_text("advance original\n")
        self.git(source, "add", "new.txt")
        self.git(source, "commit", "-q", "-m", "new")
        output, _ = self.update(linked)
        self.header(output, original)

    def test_real_archive_keeps_revision_inside_unrelated_repository_without_git(self):
        source = self.source("exported repository")
        expected = self.git(source, "rev-parse", "HEAD")
        outer = self.source("unrelated repository")
        (outer / "unrelated.txt").write_text("different parent repository\n")
        self.git(outer, "add", "unrelated.txt")
        self.git(outer, "commit", "-q", "-m", "unrelated parent")
        self.assertNotEqual(expected, self.git(outer, "rev-parse", "HEAD"))
        archive = subprocess.check_output(["git", "archive", "HEAD"], cwd=source)
        extracted = outer / "archive"
        with tarfile.open(fileobj=io.BytesIO(archive)) as bundle:
            extract_archive(bundle, extracted)
        self.assertIn(expected, (extracted / ".git-archive-revision").read_text())
        output, _ = self.update(extracted, None, True, "-DCMAKE_DISABLE_FIND_PACKAGE_Git=TRUE")
        self.header(output, expected)
        build = self.root / "archive build"
        self.command(CMAKE, "-S", extracted, "-B", build)
        self.command(CMAKE, "--build", build)
        self.header(build / "include/qore/intern/git-revision.h", expected)

    def test_fixture_from_an_expanded_archive_file_is_archived_with_its_own_revision(self):
        # as in a source tree extracted from a git archive, where export-subst has expanded the file (qore#8425)
        stale = "6c72325edb25775c619a0f8f55d9b093e6856e88"
        expanded = self.root / "expanded .git-archive-revision"
        # from the template: this tree's file may itself be expanded (an archive build)
        expanded.write_text(archive_revision_template(ROOT / ".git-archive-revision").replace(ARCHIVE_PLACEHOLDER,
                                                                                               stale))
        self.assertIn(stale, expanded.read_text())
        source = self.source("from expanded", archive_revision=expanded)
        self.assertIn(ARCHIVE_PLACEHOLDER, (source / ".git-archive-revision").read_text())
        self.assertNotIn(stale, (source / ".git-archive-revision").read_text())
        expected = self.git(source, "rev-parse", "HEAD")
        archive = subprocess.check_output(["git", "archive", "HEAD"], cwd=source)
        extracted = self.root / "expanded archive"
        with tarfile.open(fileobj=io.BytesIO(archive)) as bundle:
            extract_archive(bundle, extracted)
        self.assertIn(expected, (extracted / ".git-archive-revision").read_text())
        output, _ = self.update(extracted, None, True, "-DCMAKE_DISABLE_FIND_PACKAGE_Git=TRUE")
        self.header(output, expected)
        # without a repository, the fixture is an unversioned copy: not the stale revision of the file it came from
        unversioned = self.source("unversioned from expanded", git=False, archive_revision=expanded)
        output, _ = self.update(unversioned)
        self.header(output, "unknown")

    def test_unversioned_copy_does_not_borrow_parent_head_or_keep_stale_identity(self):
        outer = self.source("parent")
        source = self.source("parent/unversioned", git=False)
        output = source / "old.h"
        for marker in (True, False):
            if not marker:
                (source / ".git-archive-revision").unlink()
            output.write_text('#define BUILD "stale"\n')
            self.update(source, output)
            self.header(output, "unknown")
        self.assertNotEqual("unknown", self.git(outer, "rev-parse", "HEAD"))

    def test_invalid_archive_identity_does_not_replace_output(self):
        source = self.source("invalid", git=False)
        output = source / "previous.h"
        for marker in ("", "# comments only\n", "abc\n", "unknown\n", "0" * 39 + "\n",
                       "f" * 41 + "\n", "a" * 40 + "\n" + "b" * 40 + "\n", 'bad"revision\n'):
            with self.subTest(marker=marker):
                (source / ".git-archive-revision").write_text(marker)
                output.write_text("unchanged\n")
                _, result = self.update(source, output, success=False)
                self.assertIn("Invalid", result.stderr)
                self.assertEqual("unchanged\n", output.read_text())
        for length in (40, 64):
            revision = "a" * length
            (source / ".git-archive-revision").write_text(revision + "\n")
            self.update(source, output)
            self.header(output, revision)

    def test_broken_worktree_and_missing_git_do_not_fall_back_to_archive(self):
        source = self.source("broken")
        output, _ = self.update(source)
        original = output.read_bytes()
        _, result = self.update(source, output, False, "-DCMAKE_DISABLE_FIND_PACKAGE_Git=TRUE")
        self.assertIn("Git is needed", result.stderr)
        self.assertEqual(original, output.read_bytes())
        (source / ".git/HEAD").write_text("ref: refs/heads/missing\n")
        _, result = self.update(source, output, success=False)
        self.assertIn("Cannot read the working tree revision", result.stderr)
        self.assertEqual(original, output.read_bytes())

    def test_missing_arguments_and_nonexistent_source_fail(self):
        for args in ([], ["-DSOURCE_DIR="], [f"-DSOURCE_DIR={self.root}", "-DOUTPUT_FILE="],
                     [f"-DSOURCE_DIR={self.root}/absent", f"-DOUTPUT_FILE={self.root}/out.h"]):
            with self.subTest(args=args):
                self.command(CMAKE, *args, "-P", ROOT / "cmake/UpdateGitRevision.cmake", success=False)
        self.assertFalse((self.root / "out.h").exists())


if __name__ == "__main__":
    unittest.main()
