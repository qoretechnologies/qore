#!/usr/bin/env python3
"""Run one required half of the CI unittest discovery of examples/test/runner.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import argparse
from pathlib import Path
import unittest


class RunnerLoader(unittest.TestLoader):
    def __init__(self, shard):
        super().__init__()
        self.shard = shard

    def _find_test_path(self, full_path, pattern, *args, **kwargs):
        # Partition before import, including package __init__, module skips and import failures.
        # Keep each package with its children. Python 3.14 added a namespace argument to this hook.
        entry = Path(full_path).relative_to(self._top_level_dir).parts[0]
        # The boundary balances elapsed time in Alpine jobs 287931 and 288225; it splits the test time of Ubuntu jobs
        # 289056, 289232 and 289439 between 53/47 and 57/43.
        first = entry < "test_program_state_domains.py"
        if first != (self.shard == "runner-1"):
            return None, False
        return super()._find_test_path(full_path, pattern, *args, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shard", choices=("runner-1", "runner-2"))
    args = parser.parse_args()
    suite = RunnerLoader(args.shard).discover("examples/test/runner", pattern="test_*.py")
    if not suite.countTestCases():
        parser.error(f"{args.shard} discovered no tests")
    return not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful()


if __name__ == "__main__":
    raise SystemExit(main())
