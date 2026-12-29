#!/bin/bash
# Called from the checkout root. Keep the build tree out of GitLab's per-file
# packing and preserve subsecond timestamps, executable bits and symlinks.
set -eu -o pipefail
archive=macos-build.tar
manifest() {
    python3 -I - "$1" <<'PY'
import hashlib
import sys
from pathlib import Path

build = Path("build")
libraries = sorted(build.glob("libqore*.dylib"))
build_modules = sorted(build.rglob("*.qmod"))
# The source links are part of the test interface. Directory modules have their
# link inside qlib/<module>/, while single-file modules have it directly in qlib/.
modules = build_modules + sorted(Path("qlib").rglob("*.qmod"))
count = build / "qmod-count"
if sys.argv[1] == "pack":
    count.write_text(f"{len(modules)}\n")
else:
    expected = int(count.read_text())
    if len(modules) != expected:
        raise SystemExit(f"macOS qmod count mismatch: expected {expected}, found {len(modules)}")
if not libraries or not build_modules:
    raise SystemExit("Missing libqore or qmods")
print(f"macOS qmod count: {len(modules)}", file=sys.stderr)
for path in [build / "qore", build / "qcc", *libraries, *modules]:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    print(digest.hexdigest(), path)
PY
}

case "$1" in
    pack)
        manifest pack > build/runtime.sha256
        pwd -P > build/checkout-path
        printf '%s\n' "${CI_COMMIT_SHA:?}" > build/checkout-commit
        echo "Build files: $(find build -type f | wc -l)"
        if command -v zstd >/dev/null; then
            compressor=(zstd -q -T2 -3)
            archive+=.zst
        else
            compressor=(gzip -1)
            archive+=.gz
        fi
        start=$SECONDS
        find qlib -name '*.qmod' -print0 |
            COPYFILE_DISABLE=1 tar --format pax --exclude=.git -cf - --null -T - build |
            "${compressor[@]}" > "$archive"
        bytes=$(wc -c < "$archive")
        echo "Packed $archive: $bytes bytes in $((SECONDS - start)) seconds"
        if [ "$bytes" -gt 850000000 ]; then
            echo "macOS build exceeds the 850 MB upload budget (900 MB instance limit)" >&2
            exit 1
        fi
        ;;
    unpack)
        start=$SECONDS
        if [ -f "$archive.zst" ]; then
            zstd -qd -c "$archive.zst" | tar -xf -
        else
            tar -xzf "$archive.gz"
        fi
        echo "Unpacked macOS build in $((SECONDS - start)) seconds"
        if [ "$(cat build/checkout-path)" != "$(pwd -P)" ] || [ "$(cat build/checkout-commit)" != "${CI_COMMIT_SHA:?}" ]; then
            echo "macOS build checkout path or commit differs" >&2
            exit 1
        fi
        # The second VM checked out the same sources later. Only backdate
        # tracked files, leaving the unpacked outputs and link targets alone.
        python3 -I - "$1" <<'PY'
import os
import subprocess

stamp = os.stat("build/before-configure").st_mtime_ns
for path in subprocess.check_output(["git", "ls-files", "-z"]).split(b"\0"):
    if path and os.path.isfile(path) and not os.path.islink(path):
        os.utime(path, ns=(stamp, stamp))
PY
        manifest unpack > restored.sha256
        diff -u build/runtime.sha256 restored.sha256
        echo "Verified $(wc -l < restored.sha256) runtime, compiler and module hashes"
        # qcc-format-version and qmod symlink maintenance run unconditionally.
        # qpp has no such targets. A dry run must find no work on the fresh VM.
        ninja --version
        plan=$(ninja -C build -d explain -n qpp)
        echo "$plan"
        if ! grep -Fxq 'ninja: no work to do.' <<< "$plan"; then
            echo "The restored macOS build would rebuild qpp or regenerate its build files" >&2
            exit 1
        fi
        ninja -C build -n qore qcc | awk 'END { print "Runtime dry plan lines:", NR }'
        ;;
    *) exit 2 ;;
esac
