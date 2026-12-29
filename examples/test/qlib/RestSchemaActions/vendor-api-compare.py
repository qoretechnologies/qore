#!/usr/bin/env python3
"""Runs the comparison of test/docker_test/check-vendor-api-documents.py for VendorApiDocumentCheck.qtest.

    vendor-api-compare.py <directory with qore> <document> <manifest> <action set>

Prints a JSON hash: "compatible" and "breaking", or "error".

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
import json
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location("check", ROOT / "examples/test/docker_test/check-vendor-api-documents.py")
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)

bin_dir, document, manifest, actions = sys.argv[1:]
data = Path(document).read_bytes()
base_env = check.child_env
# the test's interpreter with the modules of the tree, in place of the installed ones
check.child_env = lambda home: dict(base_env(home), PATH=bin_dir + os.pathsep + os.environ["PATH"],
                                    QORE_MODULE_DIR=os.environ["QORE_MODULE_DIR"])
check.check_installed = lambda *args: None
os.environ["PATH"] = bin_dir + os.pathsep + os.environ["PATH"]
module, manifest = manifest.split(":", 1)
try:
    compatible, breaking = check.compare({"module": module, "url": "https://vendor.example/" + Path(document).name,
                                          "manifest": manifest, "actions": actions}, data, ROOT)
    print(json.dumps({"compatible": compatible, "breaking": breaking}))
except ValueError as err:
    print(json.dumps({"error": str(err)}))
