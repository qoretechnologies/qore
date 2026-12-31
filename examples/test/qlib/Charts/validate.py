"""Validate the CHART_SCHEMA_OUTPUT=1 lines from Charts.qtest offline (requires jsonschema)."""
import json
from pathlib import Path
import sys

from jsonschema import Draft7Validator


def main():
    # Vega-Lite 6.5.0, build/vega-lite-schema.json from the npm package. See LICENSE.vega-lite.
    schema = Path(__file__).with_name("vega-lite-v6.json")
    validator = Draft7Validator(json.loads(schema.read_bytes()))
    count = 0
    for line in sys.stdin:
        if line.startswith("CHART "):
            validator.validate(json.loads(line[6:]))
            count += 1
    if not count:
        sys.exit("No Charts specifications in input")
    print(f"Validated {count} Vega-Lite specifications")


if __name__ == "__main__":
    main()
