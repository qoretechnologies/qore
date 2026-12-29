#!/usr/bin/env python3
"""Count type queries in softstring conversion (qore#10311).

Run with Valgrind and a libqore with symbols. Compare calls, not elapsed
time or an instruction budget tied to a particular build.
"""
import importlib.util
from pathlib import Path
import re
import subprocess
import tempfile

TEST = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("qore_executable", TEST / "runner/qore_executable.py")
tools = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tools)

# The first interval checks that the symbols we count are visible.
SCRIPT = r"""
%modern
%requires DataProvider
auto t = AbstractDataProviderTypeMap."softstring";
auto v = ARGV[0].toInt();
auto x = t.acceptsValue(v);
if (!getppid()) { throw "TEST-ERROR", "missing parent"; }
for (int i = 0; i < 100; ++i) {
    if (v.typeCode() != NT_INT) { throw "TEST-ERROR", "expected int"; }
}
if (!getppid()) { throw "TEST-ERROR", "missing parent"; }
for (int i = 0; i < 100; ++i) {
    x = t.acceptsValue(v);
}
if (!getppid()) { throw "TEST-ERROR", "missing parent"; }
if (x !== "42") { throw "TEST-ERROR", "wrong conversion"; }
printf("%s\n", get_module_hash().DataProvider.filename);
"""


def queries(path):
    return sum(map(int, re.findall(
        r"^cfn=(?:PseudoInt_typeCode|PseudoValue_type|f_type_VA|f_typename_VA)\(.*\ncalls=(\d+)",
        path.read_text(errors="replace"), re.MULTILINE)))


def main():
    qore = tools.select_qore()
    env = tools.child_environment(qore)
    source = TEST.parents[1] / "qlib"
    env["QORE_MODULE_DIR"] = str(source) + ":" + env.get("QORE_MODULE_DIR", "")
    with tempfile.TemporaryDirectory() as tmp:
        script = Path(tmp) / "check.q"
        script.write_text(SCRIPT)
        result = subprocess.run(["valgrind", "--tool=callgrind", "--compress-strings=no",
                                 "--dump-after=getppid", f"--callgrind-out-file={tmp}/cg",
                                 qore, "-b", "--exec-mode=ast", str(script), "42"],
                                env=env, check=True, stdout=subprocess.PIPE, text=True, timeout=600)
        if Path(result.stdout.strip()).resolve() != source / "DataProvider/DataProvider.qm":
            raise RuntimeError("expected DataProvider from the source tree")
        if queries(Path(tmp) / "cg.2") != 100:
            raise RuntimeError("could not count the control calls to int.typeCode()")
        count = queries(Path(tmp) / "cg.3")
        print(f"{count} type queries for 100 softstring conversions")
        if count > 100:
            raise AssertionError(f"{count} type queries for 100 softstring conversions")


if __name__ == "__main__":
    main()
