#!/usr/bin/env python3
"""Run the CI unittest discovery in parallel or one half of examples/test/runner.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
import io
from pathlib import Path
import unittest


class RunnerLoader(unittest.TestLoader):
    def __init__(self, shard, entry=None):
        super().__init__()
        self.shard = shard
        self.entry = entry

    def _find_test_path(self, full_path, pattern, *args, **kwargs):
        # Partition before import, including package __init__, module skips and import failures.
        # Keep each package with its children. Python 3.14 added a namespace argument to this hook.
        entry = Path(full_path).relative_to(self._top_level_dir).parts[0]
        # The boundary balances elapsed time in Alpine jobs 287931 and 288225; it splits the test time of Ubuntu jobs
        # 289056, 289232 and 289439 between 53/47 and 57/43.
        first = entry < "test_program_state_domains.py"
        if self.entry is not None:
            if entry != self.entry:
                return None, False
        elif first != (self.shard == "runner-1"):
            return None, False
        return super()._find_test_path(full_path, pattern, *args, **kwargs)


def run_entry(entry):
    # Discover one top-level module or package. unittest still handles load_tests, imports and module skips.
    suite = RunnerLoader("runner-parallel", entry).discover("examples/test/runner", pattern="test_*.py")
    output = io.StringIO()
    result = unittest.TextTestRunner(stream=output, verbosity=2).run(suite)
    return result.testsRun, result.wasSuccessful(), output.getvalue()


def run_parallel():
    # Dispatch the long modules first (pipeline 81857), then let the next free process take the next file.
    first = ("test_program_state_domains.py", "test_descendant_stacks.py", "test_watchdog.py",
             "test_qlib_tls_client_options.py", "test_leftover_processes.py", "test_cgrows_tool.py",
             "test_process_wide_registry_inventory.py")
    entries = [p.name for p in Path("examples/test/runner").iterdir()
               if p.match("test_*.py") or (p / "__init__.py").is_file()]
    entries.sort(key=lambda name: (first.index(name) if name in first else len(first), name))
    count = 0
    failed = False
    with ProcessPoolExecutor(max_workers=8) as pool:
        futures = {pool.submit(run_entry, name): name for name in entries}
        for future in as_completed(futures):
            total, ok, output = future.result()
            print(f"=== {futures[future]} ===", output, sep="\n", flush=True)
            count += total
            failed |= not ok
    print(f"Runner checks: {count} tests")
    return failed or not count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shard", choices=("runner-parallel", "runner-1", "runner-2"))
    args = parser.parse_args()
    if args.shard == "runner-parallel":
        return run_parallel()
    suite = RunnerLoader(args.shard).discover("examples/test/runner", pattern="test_*.py")
    if not suite.countTestCases():
        parser.error(f"{args.shard} discovered no tests")
    return not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful()


if __name__ == "__main__":
    raise SystemExit(main())
