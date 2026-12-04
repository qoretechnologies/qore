#!/usr/bin/python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Install the Qore sources of AOT modules in the debug-source tree.

RPM's find-debuginfo copies the sources that debugedit finds in the DWARF of
the packaged binaries; the Qore sources that no compiled code references are
not among them.  This helper installs all of them.

Installed in %install, they would be in the debug-source tree before
find-debuginfo copies the sources it found, and its cpio would refuse to
replace them.  So with --queue, %install only validates the sources and
records them in a queue file in the buildroot, and the post-install wrapper of
the Qore RPM macros runs the queue with --run-queue after find-debuginfo.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

# The queue is in the buildroot, so that %install, which recreates the buildroot, discards a queue left by a build
# that failed. --run-queue removes it before RPM looks for unpackaged files. It records no path in the buildroot:
# RPM rejects a buildroot whose files contain the path of the buildroot.
QUEUE_NAME = ".qore-aot-sources.queue"


def select_sources(buildroot, debug_prefix, sources, source_root=None):
    """Validate the sources, returning the destination directory and the files to install in it."""
    root = Path(source_root or Path.cwd()).resolve()
    buildroot = Path(buildroot).resolve(strict=True)
    prefix = Path(debug_prefix)
    if (not prefix.is_absolute() or ".." in prefix.parts
            or not prefix.is_relative_to("/usr/src/debug") or prefix == Path("/usr/src/debug")):
        raise ValueError("Use a directory below /usr/src/debug")
    destination = buildroot / prefix.relative_to("/")
    if not destination.resolve().is_relative_to(buildroot):
        raise ValueError("Debug-source destination escapes the buildroot")
    selected = {}
    for name in sources:
        source = root / name
        if not source.exists():
            raise ValueError("Missing Qore source path: " + str(name))
        if ".." in source.parts or not source.resolve().is_relative_to(root):
            raise ValueError("Qore debug sources must be files inside the source root")
        candidates = source.rglob("*") if source.is_dir() else [source]
        for path in candidates:
            if path.suffix not in (".qm", ".qc", ".q"):
                continue
            if not path.resolve(strict=True).is_relative_to(root) or not path.is_file():
                raise ValueError("Qore debug sources must be files inside the source root")
            relative = path.relative_to(root)
            target = destination / relative
            if not target.resolve().is_relative_to(destination.resolve()):
                raise ValueError("Qore debug-source target escapes its destination")
            selected[relative] = path
    return destination, selected


def install_sources(buildroot, debug_prefix, sources, source_root=None):
    destination, selected = select_sources(buildroot, debug_prefix, sources, source_root)
    # Validate all inputs before creating output. Each file is then replaced
    # atomically, preserving the source timestamp for reproducible RPMs.
    for relative, path in sorted(selected.items()):
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        descriptor, temporary = tempfile.mkstemp(prefix=".qore-source-", dir=target.parent)
        try:
            with os.fdopen(descriptor, "wb") as output, path.open("rb") as source:
                shutil.copyfileobj(source, output)
            shutil.copystat(path, temporary)
            os.chmod(temporary, 0o644)
            os.replace(temporary, target)
        finally:
            Path(temporary).unlink(missing_ok=True)
    return len(selected)


def queue_sources(buildroot, debug_prefix, sources, source_root=None):
    """Validate the sources and record them in the queue of the buildroot; returns the number of files."""
    root = Path(source_root or Path.cwd()).resolve()
    destination, selected = select_sources(buildroot, debug_prefix, sources, root)
    # find-debuginfo packages the directories that are in the debug-source tree when it runs: when it finds no
    # source in the DWARF, the directory must already exist for the sources installed after it to be packaged
    destination.mkdir(parents=True, exist_ok=True)
    entry ={"root": str(root), "prefix": str(debug_prefix), "sources": [str(name) for name in sources]}
    with (Path(buildroot).resolve(strict=True) / QUEUE_NAME).open("a", encoding="utf-8") as queue:
        queue.write(json.dumps(entry, sort_keys=True) + "\n")
    return len(selected)


def run_queue(buildroot):
    """Install the sources recorded in the queue of the buildroot and remove it; returns the number of files."""
    queue = Path(buildroot).resolve(strict=True) / QUEUE_NAME
    if not queue.is_file():
        return 0
    entries = []
    for number, line in enumerate(queue.read_text(encoding="utf-8").splitlines(), 1):
        try:
            entry = json.loads(line)
        except json.JSONDecodeError as error:
            raise ValueError(f"{queue}:{number}: invalid queue entry: {error}") from error
        if (not isinstance(entry, dict) or set(entry) != {"root", "prefix", "sources"}
                or not isinstance(entry["root"], str) or not isinstance(entry["prefix"], str)
                or not isinstance(entry["sources"], list) or not entry["sources"]
                or not all(isinstance(name, str) for name in entry["sources"])):
            raise ValueError(f"{queue}:{number}: invalid queue entry")
        entries.append(entry)
    # Validate every entry before installing any of them
    for entry in entries:
        select_sources(buildroot, entry["prefix"], entry["sources"], entry["root"])
    count = 0
    for entry in entries:
        count += install_sources(buildroot, entry["prefix"], entry["sources"], entry["root"])
    queue.unlink()
    return count


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ["--run-queue"]:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("--run-queue", dest="buildroot", required=True)
        args = parser.parse_args(argv)
        run_queue(args.buildroot)
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--queue", action="store_true",
                        help="validate the sources and install them when the queue is run")
    parser.add_argument("buildroot")
    parser.add_argument("debug_prefix")
    parser.add_argument("sources", nargs="+")
    args = parser.parse_args(argv)
    (queue_sources if args.queue else install_sources)(args.buildroot, args.debug_prefix, args.sources)


if __name__ == "__main__":
    main()
