# Charts from Qore Data

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Draft of 2026-12-29, proposed for Qore 3.1; not built yet.

## 1. Summary

A program that has finished a report, for example the late deliveries of each supplier in a month, should be able to
show it as a bar chart in a web page or in the answer of an MCP tool. Qore should not draw it. The proposal is a small
module that turns records into a standard [Vega-Lite](https://vega.github.io/vega-lite/) specification with the data in
it; the viewer draws.

What a user writes (proposed; the module `Charts` does not exist):

```qore
%requires Charts
%requires json

list<hash<auto>> rows = (
    {"supplier": "Alder", "late": 12},
    {"supplier": "Birch", "late": 7},
);
hash<ChartResult> result = make_chart(<ChartSpec>{
    "kind": ChartKind::Bar,
    "title": "Late deliveries by supplier, December 2026",
    "x": <ChartField>{"field": "supplier", "title": "Supplier", "type": ChartFieldType::Category},
    "y": <ChartField>{"field": "late", "title": "Late deliveries", "type": ChartFieldType::Number},
}, rows);
string json = make_json(result.spec);
```

The main rules:

- The hashdecls are **local input only**. The one documented format that leaves the process is Vega-Lite.
- Three kinds: bar, line and scatter. More kinds only when a user needs one.
- **Bars and lines show finished results.** Reports are grouped over all records before; the module never groups, and
  never takes a sample of a bar or line chart.
- The number of points and bytes is limited, and a sample is always named in the chart itself.
- The result never refers to a file or a URL for its data.

## 2. What exists

Checked in the code, unless a link is given.

|!Area|!Today
|Charts|nothing in this repository: no chart type, no Vega or Vega-Lite code
|Records|providers, pipelines and `DataFrame::toRecords()` give hashes with values of Qore types
|Grouping|the `group-by` processor, `DataFrame::groupBy()`, SQL; `design-pending/dpql-queries.md` proposes one form for all providers
|JSON|`make_json()`: `number` with all its digits, `NaN` and infinity as `null`, dates in the time zone of the process with its offset
|MCP|`McpServerHandler::registerUiResource()` serves an HTML document under a `ui://` address; `registerUiTool()` connects a tool to it and requires a text answer beside the data. A tool can return `structuredContent` (`McpModernProtocol.qtest`)
|Drawing|`module-cairo` draws shapes and text on PNG, SVG and PDF surfaces, without any chart layout
|JavaScript|`module-v8` runs JavaScript in Qore, with a restricted mode without files, processes and network
|Vega-Lite|the current major version is **6** (6.5.0, [releases](https://github.com/vega/vega-lite/releases)); the schema is `https://vega.github.io/schema/vega-lite/v6.json` ([specification](https://vega.github.io/vega-lite/docs/spec.html)); BSD 3-clause license

## 3. The input

```qore
public enum ChartKind : string { Bar = "bar", Line = "line", Scatter = "scatter", }

public enum ChartFieldType : string { Number = "number", Category = "category", Time = "time", }

public hashdecl ChartField {
    string field;
    #! The text on the axis or legend; include the unit
    string title;
    enum<ChartFieldType> type;
}

public hashdecl ChartSpec {
    enum<ChartKind> kind;
    string title;
    #! A text below the title, such as the time of the data
    *string note;
    hash<ChartField> x;
    hash<ChartField> y;
    #! One color for each value
    *hash<ChartField> series;
}

public hashdecl ChartOptions {
    int max_points = 2000;
    int max_bytes = 1048576;
    #! For scatter only: more points than max_points give a random sample
    bool sample = False;
    #! The start value for the sample; the same input and start value give the same sample
    *int seed;
    #! For a sample: records read at most; more is an error
    int max_scan = 10000000;
}

public hashdecl ChartResult {
    #! The Vega-Lite specification
    hash<auto> spec;
    #! Records read, points in the chart, points without a value, sampled or not, bytes of the data
    hash<ChartInfo> info;
}
```

|!Kind|!`x`|!`y`|!Several records for the same `x` and series
|bar|category|number|an error (`CHART-DUPLICATE-KEY`): the data is not grouped
|line|time or number|number|the same error; the module sorts by `x`
|scatter|number or time|number|allowed

`field` is the name of a top-level key of the record; a record with nested hashes goes through the `select-fields`
processor first. A series is a category with a color. Bars of a series stand beside each other (`xOffset`), not stacked,
as a stack of averages has no meaning. Bars start at zero; categories and series keep the order in which they first
appear in the records.

`make_chart()` takes a list or any `AbstractIterator` with hash values. So it works with the results of providers and
pipelines without knowing them.

## 4. The output

For the sketch in section 1:

```json
{
  "$schema": "https://vega.github.io/schema/vega-lite/v6.json",
  "title": {"text": "Late deliveries by supplier, December 2026"},
  "data": {"name": "points"},
  "datasets": {"points": [{"x": "Alder", "y": 12}, {"x": "Birch", "y": 7}]},
  "mark": {"type": "bar"},
  "encoding": {
    "x": {"field": "x", "type": "nominal", "sort": null, "title": "Supplier"},
    "y": {"field": "y", "type": "quantitative", "title": "Late deliveries"},
    "tooltip": [
      {"field": "x", "type": "nominal", "title": "Supplier"},
      {"field": "y", "type": "quantitative", "title": "Late deliveries"}
    ]
  }
}
```

- **A [named dataset](https://vega.github.io/vega-lite/docs/data.html).** The specification is complete, and a viewer
  can replace the data by its name, for example with Vega's [`view.data()`](https://vega.github.io/vega/docs/api/view/),
  without a change of the rest.
- **The keys are always `x`, `y` and `series`** (and `x_text`, `y_text`, section 6). In Vega-Lite, dots and brackets in
  a field name [mean nested values](https://vega.github.io/vega-lite/docs/field.html); fixed keys need no quoting, make
  the data smaller and leave out all other fields of the records. Users see the titles.
- **Nothing else.** No `url`, no `transform`, no expressions, no `usermeta`. In particular no `usermeta.embedOptions`,
  with which a specification can set options of [Vega-Embed](https://github.com/vega/vega-embed).
- No colors, fonts or sizes: the viewer sets its theme. A program can add Vega-Lite keys to the hash; that is then its
  own specification, and the rules of this document do not hold for it.

**Versions.** The documentation of the module names the major version of Vega-Lite. A new major version is an option
first, and becomes the default only with a release note, as stored charts and pages depend on it.

## 5. All records, or some points

|!Topic|!Report (bar, line)|!Raw points (scatter)
|Question|how many, how much, for each supplier or day|is there a relation, are there outliers
|Data|groups over **all** records that the user may see, up to a stated time|single records
|Too much data|coarser groups, or the first N with that stated|a sample, if the user asks for it
|Who reduces it|the source or a pipeline, before the module|the module

A chart of the first 2000 of 48,312 deliveries grouped by supplier looks right and is wrong. So the input of a report
must be complete: grouped in the source, or in a pipeline that has read everything. The module cannot check this; that
it finds no duplicate keys proves nothing about missing records. Three things belong to the report:

- **What is counted.** A share of late deliveries needs all *expected* deliveries, also those for which nothing arrived.
  A chart of the received messages does not show the missing one.
- **Until when.** `note` should give the time of the data ("until 2026-12-28 24:00, Europe/Prague").
- **What was left out.** "The 20 suppliers with most late deliveries" is part of the title when the query had a limit.

### 5.1 Limits

|!Limit|!Default|!When reached
|`max_points`|2000|bar and line: `CHART-LIMIT-EXCEEDED`, with the advice to use coarser groups. Scatter: the same error, or a sample with `sample`
|`max_bytes`|1 MiB of JSON for the dataset, with its separators and with exact texts that are added to all records later (section 6)|the error. With `sample` it counts the records kept at the moment (a replaced record no longer counts), not all that were read
|`max_scan`|10 million records, with `sample` only|the error, without a chart: the first part of an input is not a random sample of it

The numbers are first values, to be set by the measurements of section 10. With `sample` the module reads the whole
input and keeps at most `max_points` records (reservoir sampling: each record has the same chance), so memory stays
bounded. Without an end, an input stops at `max_points`, or with `sample` at `max_scan` or when the program is
cancelled; no case gives a chart.

A sample adds a line to the subtitle, "Random sample: 2,000 of 48,312 points", so that it is also in a picture of the
chart. Outliers can be missing in a sample, and the documentation says so. Groups of a histogram are named by their
borders in the axis, with which end belongs to the group.

## 6. Values

|!Value|!In the chart
|`NOTHING`, `NULL`, `NaN`, infinity in `y`|`null`, **never 0**. Vega-Lite [breaks a line](https://vega.github.io/vega-lite/docs/invalid-data.html) there and shows no bar or point. The number of these is in `info`
|a missing group|not visible: a line goes straight from Monday to Wednesday if there is no record for Tuesday. The report has to give a record for each day, with 0 or `NULL`; the module cannot know which is right
|the same in `x`, or no value in `series`|an error; the report decides on a name such as "unknown"
|`int`, `number`|all digits in the JSON, but a viewer in JavaScript calculates with 64-bit floating point numbers, about 15 digits. A number outside their range is an error. If one value of an axis has more than 15 digits, all records get its exact text (`x_text`, `y_text`)
|different `x` that become the same|two numbers or times can be equal for the viewer. In a line this is an error, as for duplicates; in a scatter chart the points lie on each other
|text in a `Number` field|an error, no conversion
|date with `Time`|in UTC with `Z`, whatever the time zone of the process, and a UTC scale. Vega-Lite reads such a text as an instant but [shows local time by default](https://vega.github.io/vega-lite/docs/timeunit.html), so without the scale two users would see different days. JavaScript has milliseconds, Qore microseconds: for times the records always have the exact text in UTC (`x_text`)
|relative date|an error; convert it to a number of minutes or hours and name the unit

**The tooltip is always written out.** By [default](https://vega.github.io/vega-lite/docs/tooltip.html) it shows the
fields of the encoding, so not `x_text` and `y_text`. The specification names its fields, and takes the text where there
is one.

**Days and time zones.** Vega-Lite knows UTC and the zone of the viewer, but no other. "Late by day" in Prague is
therefore grouped in Qore, by the local date, and given as `Category` with the text `2026-12-01`, in a bar chart. The
same way works for weeks, months and hours, and there is no question about days with 23 or 25 hours. A time axis with
the clock of another zone is not possible in the first version; the axis title says "UTC".

## 7. Where it lives

A user module of its own, `qlib/Charts.qm`, that needs only the `json` module (to measure the size).

|!With|!How|!Needed by the module
|a list of hashes|directly|-
|a data provider|the iterator of a search|no
|a pipeline|the collected output records, when the pipeline is finite and has ended|no
|`DataFrame`|`toRecords()`, which makes all rows at once: group or cut the data in the `DataFrame` first|no
|a query with groups (`design-pending/dpql-queries.md`)|its iterator; the output names are the fields|no

So a chart needs no machine learning library, no browser and no JavaScript engine in Qore, and the binary modules stay
optional. It is not a part of `DataProvider`: a chart is for people, and most programs with providers have none. A
pipeline stage could come later if somebody needs it. Data in Arrow format for large point sets would be a separate
adapter, as it is no longer plain Vega-Lite.

The module shares two topics with media data in pipelines: counting blocks by bytes and not only by records, and putting
values with different clocks on one time axis. If a common function for the size of records exists, it is used here.

## 8. Use

### 8.1 In a web page

The page loads its own copies of the libraries, and sets the options that a specification must not decide:

```html
<div id="chart"></div>
<script>
const refuse = () => Promise.reject(new Error("no external data"));
vegaEmbed("#chart", spec, {
    mode: "vega-lite", ast: true, actions: false,
    loader: {load: refuse, sanitize: refuse, http: refuse, file: refuse}
});
</script>
```

A loader that refuses is not enough for a specification from somewhere else. The page accepts only what this module
makes: it checks the keys against the short list of section 4 and refuses all others, such as `url`, `transform`,
`params` and `usermeta`, at every level and with the types of their values. The policy of the host is the second barrier.

`ast: true` uses the [interpreter](https://vega.github.io/vega/usage/interpreter/) of Vega, as the normal way creates
functions from text, which a strict content security policy forbids. If JSON is written into an HTML page, `</script>`
in a title or a name must not end the script: the page fetches the JSON, or `<` is written as `\u003c`.

### 8.2 In the answer of an MCP tool

```qore
# in a class that inherits McpServerHandler
registerUiResource("ui://reports/chart", "chart", "Shows a chart", chart_page);
registerUiTool("late_deliveries", "Late deliveries by supplier", NOTHING, \lateDeliveries(),
    <McpUiToolMeta>{"resourceUri": "ui://reports/chart"});

hash<auto> lateDeliveries(*hash<auto> args) {
    # getReport() returns the hash<ChartResult> and the text of the report
    hash<auto> report = getReport(args);
    return {
        "content": ({"type": "text", "text": report.text},),
        "structuredContent": {"chart": report.result.spec},
    };
}
```

By the [MCP Apps
specification](https://github.com/modelcontextprotocol/ext-apps/blob/main/specification/2026-01-26/apps.mdx), the host
gives the result to the page, which draws `structuredContent.chart`. One page serves all charts of a server.

- **The text must be enough:** the title, the numbers as a short table, the note and the size of a sample. Many hosts
  show only this. `make_chart_text()` (proposed) writes it from the `ChartResult`, so the input is read once.
- **The data goes to every client.** `structuredContent` is a part of [ordinary tool
  results](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#structured-content), and the server
  sends it also to clients without the extension. The Apps specification says that it is not added to the context of the
  model; other hosts may do so or pass it on. So the caller must be allowed to see every point, not only the text.
- **The page brings everything with it.** The default policy of the specification allows no connections, and scripts
  only from the page itself. The minified files of Vega 6, Vega-Lite 6 and Vega-Embed 7 are 867 kB, before compression.
  The page uses fixed versions.
- The page needs no `connectDomains`. This tells the host that no connection is intended; it does not prove that data
  stays there.

## 9. Failure cases and security

|!Case|!Result
|a field is in no record|`CHART-DATA-ERROR` with the name and the known fields; a field missing only in some records is a missing value
|no records|a chart without points and "No data" in the subtitle, as an empty report is a valid answer
|a value of the wrong type|`CHART-DATA-ERROR` with the number of the record and the field, without the value
|an error of the input iterator|goes to the caller; there is no result with half of the data
|text in names, titles, values|always data: JSON strings, never a part of an expression. A test shows `<img onerror=...>` as text in axis, legend and tooltip
|a very long text|titles, categories and exact numbers have a limit of characters, so one value cannot fill the memory of the result; two categories that become equal by this are an error
|data of a user in a chart|the module gives away exactly the fields of `x`, `y` and `series`. A chart has the data in it, so it must be protected and stored like the report. Small groups can show single persons; the report decides
|sandbox|pure calculation: no files, network or processes, so no functional domain. The limits for memory and time of the program apply to reading the input

A host that shows charts of *another* origin cannot rely on this module and needs its own policy, as in section 8.1.

## 10. Tests

- **The test that can disprove the approach:** a program with 5 million records, for bar (all grouped in a pipeline, 200
  groups) and scatter (sample). Measured are the size of the JSON, the time until the chart is visible in a browser with
  the interpreter, and the peak memory of Qore. The aim is: memory does not grow with the number of records, and a chart
  with the default limits is visible in less than a second on a normal laptop. Measured is the whole page with result
  and libraries in a real MCP host. If it is too slow there, a picture made on the server is the better way for MCP; the
  format for other viewers is not touched by this.
- Every output of the tests is checked with the official JSON schema of version 6, stored with the tests.
- The numbers in the chart are compared with a separate calculation over all records.
- Values: `null` at the start, in the middle and at the end; only `null`; 30 digits in one of many records, in `x` and
  `y`, read back from the tooltip; integers above 2^53; `NaN`; numbers and times that become equal; dates at both
  changes of summer time, with the process in three time zones, giving the same bytes, and with the browser in three,
  giving the same axis and tooltip.
- Limits: exactly at and one above; an iterator that never ends, with and without `sample`; a replaced record that was
  larger; the same sample for the same start value; a statistical test that all records have the same chance.
- MCP: the client and server of the existing loopback tests; the text without the extension.
- In a browser with a strict policy: the page refuses specifications with `url`, `params` or `usermeta`, and no request
  leaves it.

### 10.1 A second consumer

The first consumer is the report on deliveries in an MCP host. The format is proven only if a second program, which has
none of our code, uses the **same bytes**: `vl-convert` makes an SVG of them, in which the test counts bars and reads
the labels. A plain web page with the published libraries is the third. If one of them needs a change of the JSON, the
change goes into the module, not into the consumer. Until then, the format is called experimental.

## 11. Pictures (not in the first version)

E-mail, PDF reports and hosts without scripts need a picture. Compared for later:

|!Way|!For|!Against
|`module-v8` with Vega|in the process; SVG without a browser; the restricted mode has no files and network|needs a matching Node.js library; Vega and its text measurement in that mode are not tested; the libraries must be delivered; memory of the engine
|`module-cairo` with an own layout|small, no JavaScript, also PDF|axes, scales, legends and text layout would be written again, and the same chart would look different in the browser
|`module-cairo` for SVG to PNG|a second step after another way made the SVG|makes no chart by itself; needs librsvg
|[`vl-convert`](https://github.com/vega/vl-convert)|one program for SVG, PNG, JPEG and PDF from Vega-Lite; can refuse external data|a separate program to install, with a JavaScript engine in it; a sandbox must allow it to start a process
|the [command line tools](https://vega.github.io/vega-lite/usage/compile.html) of Vega-Lite|made by the project itself|need Node.js, and `canvas` for PNG
|the browser of the viewer|nothing to install|only when a person looks at the chart

Recommended: none is required by the module. The documentation shows `vl-convert` as an external program, which is also
the second consumer. After that, `module-v8` is tried with the same files and compared with it. An own layout is not
planned.

## 12. Steps

|!Step|!Needs|!Done when
|1: `Charts` with bar and line|-|the schema and value tests pass
|2: the MCP example and its page|1|the report on deliveries is visible in one real host, and its text without it
|3: scatter with a sample|1|the limits and the 5 million record test pass
|4: second consumer|1|`vl-convert` and a plain page use the same bytes; the format is no longer experimental
|5: pictures|4, and a user who needs them|a proposal of its own

Out of scope: other kinds (pie, map, histogram as a kind, heat map), layers and dashboards, interaction beyond the
tooltip, live charts, themes, reading Vega-Lite into the hashdecls, and an editor.

## 13. Alternatives

|!Alternative|!Why not
|Give the hashdecls to remote viewers as JSON|a second format to describe, version and draw, which nobody else reads
|Write Vega-Lite by hand, without a module|possible today, and still possible. But every program would solve limits, `null`, digits and time zones again
|Hashdecls for all of Vega-Lite|its schema is a file of 1.9 MB and changes with each version
|Let Vega-Lite group the raw records|sends all records to the viewer, is slow, and shows wrong totals as soon as the data is cut
|Vega in place of Vega-Lite|more control, but long specifications that people cannot read
|Another library (ECharts, Plotly)|good in the browser, but its JSON belongs to one library; Vega-Lite has a published schema and several programs that read it
|A picture only|no tooltip, no text for screen readers, and needs a drawing engine on the server

## 14. Open questions

|!#|!Question|!Recommendation
|1|The name of the module?|`Charts`
|2|Who delivers the JavaScript libraries for the MCP page?|not Qore: the example has a script that gets fixed versions and checks their hashes. A page in a module would make us responsible for updates of the libraries
|3|Is a sample made only on request?|yes; without the option a scatter chart with too many points is an error
|4|Is `max_scan` needed beside the limits of the program?|yes; a program without limits would read for ever
|5|A time axis in a named zone?|not now. Possible later as clock time written as UTC, with the zone in the title; but then the data does not say what it means
|6|Are other data shown in the tooltip?|no; later a list of named fields, if needed

## 15. Not checked

- Nothing was built or measured. The limits, the time in a browser and the use in a real MCP host are assumptions until
  the tests of section 10.
- Whether Vega-Embed uses all parts of the `loader` in section 8.1 as shown.
- Vega in the restricted mode of `module-v8`, and the quality of text in SVG from `vl-convert`.
- The size of the libraries is from the files of version 6 and 7 on a public CDN on the day of this draft.
