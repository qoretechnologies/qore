# Charts from Qore records

The Charts 1.0 module builds Vega-Lite v6 specifications for finished reports.
The caller computes groups over the entire input before calling `make_chart()`.
For example, to compare average delivery times by city, pass one row per city with its average.
Averaging a sample or stacking city averages would change the meaning of the report.

## Input and output

`make_chart(spec, rows, opts)` accepts a `ChartSpec`, a list of hashes or an AbstractIterator
of hashes, and optional `ChartOptions`. Both overloads use the same builder.
The result holds the Vega-Lite document in `spec` and counts in `info`.
`make_chart_text(result)` reads the retained points once more for a plain text table.
The table uses round-trip float precision. It replaces each control character and Unicode
line or paragraph separator in labels, titles and notes with a space so that each point
occupies one line and each value one cell. The original strings remain in the specification.
The iterator is never rewound. Its exceptions propagate.

|!Kind|!x|!y|!Rows with the same x and series
|Bar|Category|Number|Error
|Line|Number or Time|Number|Error
|Scatter|Number or Time|Number|Allowed

Categories and series are strings. Bars start at zero and keep input order.
Series use color and stand side by side for bars. Sorting lines by x leaves the
order of the legend intact. A hash tracks the pair of x and series for bars and
lines. It compares times at millisecond resolution and numbers at double precision,
so two distinct keys that coincide in the viewer give `CHART-DUPLICATE-KEY` too.

A missing, NOTHING, null or nonfinite y becomes JSON null. This breaks a line or omits a mark.
Supply a row with a null y to show a gap for a day with no records.
The output counts missing y values among the retained points. Empty input gets a
"No data" subtitle. Nonempty input with no y key anywhere, missing x or requested series,
numeric strings, relative dates and incompatible fields give `CHART-DATA-ERROR`.
Errors identify the field and row without quoting its value.

Only UTC years 0000 through 9999 are accepted. Time values use UTC with a Z suffix and a UTC scale. Time tooltips show microseconds.
A viewer can round numeric values. When a retained number has more than 15 digits,
the builder adds text for that axis to all retained rows and uses it in the tooltip.
This also covers rows seen before the first high precision value.

## Resource limits

|!Option|!Default|!Scope
|max_points|2000|Retained points
|max_bytes|1048576|UTF-8 bytes of compact dataset JSON
|max_scan|10000000|Rows read when sampling is enabled

The caller can raise any limit. These bounds do not protect against the caller's own code.
A further row detects overflow of the row limits. Strings are limited to 4096 characters.
The byte count includes brackets, separators and tooltip text. The builder charges each
retained row on arrival, subtracts replaced rows, charges any text added to earlier rows
and checks the complete dataset at the end. Overflow gives `CHART-LIMIT-EXCEEDED`
without a partial report.

Only scatter accepts `sample = True`. The first max_points rows fill a reservoir.
For row n beyond that, choose a slot uniformly from 0 to n minus one. Replace that slot
if it is inside the reservoir. Even discarded records undergo validation.
Use a seed to reproduce a sample in the same input order. Samples can omit outliers.
The subtitle identifies an actual sample and gives its size and the full record count.

## Display and validation

Field names select literal top-level keys, including dots and brackets.
Only selected values enter `datasets.points`, under fixed keys x, y, series, x_text and y_text.
There is no option for a URL, expression, transform or viewer configuration.
Protect the JSON like the source report. Fetch it separately from HTML, render all
labels and plain text as text, and apply the viewer's own policy to external specifications.

Run the QUnit test with Charts on the module path. To check the emitted documents offline
with Python jsonschema, run the following in a shell with pipefail enabled.

```sh
CHART_SCHEMA_OUTPUT=1 qore examples/test/qlib/Charts/Charts.qtest |
    python3 -IB examples/test/qlib/Charts/validate.py
```

The test directory includes the schema from the vega-lite 6.5.0 npm package
(`build/vega-lite-schema.json`) and its BSD 3-clause license in `LICENSE.vega-lite`.
