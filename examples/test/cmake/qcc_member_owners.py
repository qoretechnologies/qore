"""Compare qcc emission with a separate preload of each member.

Capture stderr alone from one batch with QORE_AOT_TRACE_MEMBER_OWNERS=1.
Set this variable only for qcc. Any Qore process that inherits it can also
write trace lines to stderr. Source and object paths must be valid UTF-8
for the JSON trace.
Use the same qcc, include and module paths here. Give the directory containing
only the member .qo files, and the canonical main source as seen by qcc.
This check writes observations. It never changes the compiled objects.
"""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
import tempfile


def events(lines):
    for line in lines:
        if line.startswith("qcc-owner "):
            yield json.loads(line[len("qcc-owner "):])
        elif "qcc-owner " in line:
            raise ValueError("mixed trace output, capture qcc stderr separately")


def preload(qcc, member=None):
    env = dict(os.environ, QORE_AOT_TRACE_MEMBER_OWNERS="1")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        directory = root / "preload"
        directory.mkdir()
        if member:
            (directory / member.name).symlink_to(member.resolve())
        source = root / "probe.qc"
        source.write_text("%modern\npublic class StandaloneMemberLoadProbe {}\n")
        result = subprocess.run([qcc, "-c", "--parse-option=PO_MODERN", "-L", directory,
                                 "-o", root / "probe.qo", source], env=env, stdout=subprocess.DEVNULL,
                                stderr=subprocess.PIPE, text=True, timeout=240)
        lines = result.stderr.splitlines()
        observed = defaultdict(set)
        for event in events(lines):
            observed[event["event"]].add(event["module"])
        diagnostic = next((line for line in lines if line and not line.startswith("qcc-owner ")), "")
        return result.returncode, observed, diagnostic


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("objects", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--main", type=Path)
    parser.add_argument("--qcc", default="qcc")
    parser.add_argument("--jobs", type=int, default=1)
    args = parser.parse_args()
    sources = defaultdict(list)
    uses = defaultdict(set)
    with args.trace.open() as stream:
        for event in events(stream):
            if event["event"] == "member":
                sources[Path(event["object"]).name].append(event["source"])
            elif event["event"] == "use":
                uses[event["source"]].add(event["module"])

    objects = sorted(args.objects.glob("*.qo"))
    if not objects or set(sources) != {obj.name for obj in objects}:
        parser.error("trace and member directory must describe the same nonempty set of objects")
    primary = str(args.main.resolve()) if args.main else None
    if sum(names.count(primary) for names in sources.values()) != 1:
        primary = None
    status, control, diagnostic = preload(args.qcc)
    if status:
        parser.error(f"empty preload failed: {diagnostic}")

    def check(obj):
        status, observed, diagnostic = preload(args.qcc, obj)
        names = sources[obj.name]
        source = names[0] if len(names) == 1 else ""
        predicted = uses.get(source, set()) if source else set()
        reads = observed["read"] - control["read"]
        reasons = []
        if not primary:
            reasons.append("no main")
        elif source == primary:
            reasons.append("main")
        if not source:
            reasons.append("ambiguous source")
        if status:
            reasons.append("load failed")
        if not observed["request"]:
            reasons.append("no request evidence")
        if reads - predicted:
            reasons.append("missing owner")
        return {"member": obj.name, "source": source, "result": status, "full": reasons,
                "requests": sorted(observed["request"]), "reads": sorted(reads),
                "uses": sorted(predicted), "missing": sorted(reads - predicted),
                "error": diagnostic if status else ""}

    counts = Counter()
    with args.out.open("x") as out, ThreadPoolExecutor(args.jobs) as executor:
        for row in executor.map(check, objects):
            print(json.dumps(row, sort_keys=True), file=out, flush=True)
            counts["full" if row["full"] else "measured"] += 1
            counts.update(row["full"])
    print(len(objects), dict(counts))


if __name__ == "__main__":
    main()
