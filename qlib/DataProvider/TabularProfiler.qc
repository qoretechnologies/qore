# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore TabularProfiler class definition

/* TabularProfiler.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! A rectangular range of cells
/** Rows and columns are 0-based and inclusive in a @ref TabularSheetGrid and 1-based and inclusive in a profile

    @since %DataProvider 3.9
*/
public hashdecl TabularCellRange {
    #! The first row
    int first_row;
    #! The last row
    int last_row;
    #! The first column
    int first_col;
    #! The last column
    int last_col;
}

#! A range of rows, 1-based and inclusive
/** @since %DataProvider 3.13
*/
public hashdecl TabularRowRange {
    #! The first row
    int first;
    #! The last row
    int last;
}

#! The raw cells of one sheet of a spreadsheet or of a text file such as a CSV file
/** @since %DataProvider 3.9
*/
public hashdecl TabularSheetGrid {
    #! The sheet name
    string name;

    #! True if the sheet is hidden
    bool hidden = False;

    #! The cell values read, row by row from the first row of the sheet; a row can omit trailing empty cells
    list<list<auto>> rows = ();

    #! The number of rows in the sheet, when more rows exist than were read
    *int row_count;

    #! Merged cell ranges, 0-based
    list<hash<TabularCellRange>> merged = ();

    #! Formula text by A1 cell reference (for example \c "B7"), without the leading \c "="
    hash<string, string> formulas = {};
}

#! The text format of a delimited text file
/** @since %DataProvider 3.9
*/
public hashdecl TabularTextFormat {
    #! The field separator
    string separator;

    #! The character encoding
    string encoding;

    #! True if the file starts with a byte order mark
    bool bom = False;

    #! The line ending: \c "\n", \c "\r\n", or \c "\r"
    string eol;

    #! The field quote character
    /** @since %DataProvider 3.9 */
    string quote = "\"";
}

#! The raw cells of a workbook or text file, the input to @ref TabularProfiler
/** @since %DataProvider 3.9
*/
public hashdecl TabularWorkbookGrid {
    #! The source format, for example \c "xlsx", \c "ods", or \c "csv"
    string format;

    #! The sheets; a text file has one sheet
    list<hash<TabularSheetGrid>> sheets = ();

    #! Named ranges by name, as references such as \c "Sheet1!$A$1:$D$20"
    hash<string, string> named_ranges = {};

    #! The text format of a delimited text file
    *hash<TabularTextFormat> text_format;
}

#! Options for @ref TabularProfiler::profile()
/** @since %DataProvider 3.9
*/
public hashdecl TabularProfileOptions {
    #! The number of sample data rows returned per sheet
    int sample_rows = 5;

    #! If True, sample values and counter-examples are redacted to their shape
    bool redact = True;

    #! The maximum number of counter-examples returned per column
    int max_counter_examples = 3;

    #! The number of leading rows searched for the header row
    int header_search_rows = 20;

    #! The 1-based row holding the column names, or 0 if the sheets have none
    /** When not set, the header row of each sheet is found from its content: the first of the leading
        @c header_search_rows rows that holds labels and whose next row with content is data (when every leading row
        holds labels, the first label row as wide as the widest row; see also
        @ref tabular_profiler_header_uncertain "Uncertain Header Rows"); when set, it is used for every sheet,
        as the user who knows the file says it: the rows with content above it are title rows, the data starts on
        the next row, and the columns are named from it; a row below the last row with content gives no data region
        and no column (the rows with content above it are still title rows); with 0, every row from the first row
        with content is data, and no @c no_header_row finding is reported; the finding @c header_row_uncertain is not
        reported for a header row that is set, nor with 0.  A header row that is set is one row: no row of group names
        above it is found (see @ref tabular_profiler_header_rows "Headers of Two Rows"), and the columns are named
        from its own cells only, so names merged down into it from the row above give no name

        @since %DataProvider 3.13
    */
    *int header_row;
}

#! A finding about a sheet: a structural feature or a problem that affects how the data is read
/** @since %DataProvider 3.9
*/
public hashdecl TabularProfileFinding {
    #! The finding code; see @ref TabularProfiler for the codes
    string code;

    #! The 1-based row the finding refers to, if any
    *int row;

    #! The 1-based column the finding refers to, if any
    *int col;

    #! A detail value, such as the duplicated header or a list of formula functions
    auto detail;
}

#! How a column writes amounts and rates as text: the parts around the number
/** Describes the number mask shapes \c "(...)", a trailing \c "-", a currency symbol or code before or after the
    number, and \c "%"

    @since %DataProvider 3.9
*/
public hashdecl TabularAmountFormat {
    #! The currency symbol (such as \c "€") or ISO 4217 code (such as \c "EUR") written with the numbers, if any
    *string currency;

    #! Where the currency is written: \c "before" or \c "after" the number
    *string currency_position;

    #! True if a space separates the currency from the number
    bool currency_space = False;

    #! True if the numbers are percentages, written with \c "%"
    bool percent = False;

    #! True if negative numbers are written in parentheses, as in \c "(1,234.00)"
    bool parentheses = False;

    #! True if negative numbers are written with a trailing minus, as in \c "1.234,56-"
    bool trailing_minus = False;
}

#! The profile of one column of a sheet's data region
/** @since %DataProvider 3.9
*/
public hashdecl TabularColumnProfile {
    #! The 1-based column index
    int index;

    #! The column letter, for example \c "A"
    string letter;

    #! The header label, if the sheet has a header row and the cell is not empty
    /** For a header of two rows, the column's cells of both rows joined from the top with one space; see
        @ref tabular_profiler_header_rows "Headers of Two Rows"
    */
    *string header;

    #! The inferred type: \c "string", \c "int", \c "number", \c "date", \c "bool", or \c "empty"
    string type;

    #! The share of non-empty cells matching the inferred type, from 0 to 1
    float confidence = 1.0;

    #! The number of non-empty data cells
    int non_empty = 0;

    #! The number of empty data cells
    int empty = 0;

    #! True if some dates are stored as text
    bool dates_as_text = False;

    #! The pattern of dates stored as text, for example \c "DD.MM.YYYY"
    *string date_format;

    #! The format of numbers stored as text: \c "decimal_comma" or \c "decimal_point"
    *string number_format;

    #! For numbers stored as text with a currency, \c "%", parentheses or a trailing minus: how they are written
    /** @since %DataProvider 3.9 */
    *hash<TabularAmountFormat> amount_format;

    #! True if the column holds digit strings with leading zeros, such as identifiers
    bool leading_zeros = False;

    #! A text column with only two values that are not a known yes/no pair (redacted unless disabled)
    /** @since %DataProvider 3.9 */
    *list<auto> two_values;

    #! For a yes/no column: the values read as true, as the file writes them
    /** @since %DataProvider 3.9 */
    *list<string> bool_true;

    #! For a yes/no column: the values read as false, as the file writes them
    /** @since %DataProvider 3.9 */
    *list<string> bool_false;

    #! For a yes/no column marked with one value (such as \c x or \c ✓): an empty cell means false
    /** @since %DataProvider 3.9 */
    bool empty_is_false = False;

    #! Cells that do not match the inferred type: \c row (1-based) and \c value
    list<hash<auto>> counter_examples = ();

    #! Text cells that stand for a missing value, such as \c n/a or \c -: each marker with its number of cells
    /** Markers come from the fixed @ref TabularProfiler::EmptyMarkers vocabulary and are matched exactly as written
        (after trimming whitespace), so they are reported unredacted: no other cell text is reported here.  No value
        if the column has none.

        A hash key is held in the default encoding of the process (see @ref tabular_profiler_encoding): a marker that
        this encoding cannot represent, such as \c "—" in a process whose default encoding is \c ISO-8859-1, is
        reported under its Unicode code points, each written as \c U+ and at least four upper-case hex digits and
        separated by a space, as in \c "U+2014" for \c "—", \c "U+2013" for \c "–" and \c "U+2026" for \c "…"; no
        marker of the vocabulary has this form.  A process whose default encoding is \c UTF-8 reports every marker as
        it is written.

        @since %DataProvider 3.9
    */
    *hash<string, int> empty_markers;
}

#! The profile of one sheet
/** @since %DataProvider 3.9
*/
public hashdecl TabularSheetProfile {
    #! The sheet name
    string name;

    #! True if the sheet is hidden
    bool hidden = False;

    #! The number of rows in the sheet
    int row_count = 0;

    #! The 1-based header row: the one given in the @c header_row profile option, else the one found; the row of the
    #! column names, after which the data starts
    /** A header of two rows (see @ref header_rows) ends with this row
    */
    *int header_row;

    #! The 1-based rows of a header of two rows: a row of group names over the row of the column names
    /** Set only when the header has two rows; @ref header_row is then its \c last row.  A header row given in the
        @c header_row profile option is one row.  See @ref tabular_profiler_header_rows "Headers of Two Rows".

        @since %DataProvider 3.13
    */
    *hash<TabularRowRange> header_rows;

    #! The merged cell ranges that cover the rows of the header, 1-based
    /** @since %DataProvider 3.13
    */
    list<hash<TabularCellRange>> header_merged = ();

    #! The 1-based rows above the header that hold titles or banners
    list<int> title_rows = ();

    #! The 1-based data region below the header
    *hash<TabularCellRange> data_region;

    #! The 1-based totals and subtotal rows in the data region
    list<int> totals_rows = ();

    #! Runs of empty rows inside the data region: \c first_row and \c last_row (1-based)
    list<hash<auto>> blank_row_gaps = ();

    #! The columns of the data region
    list<hash<TabularColumnProfile>> columns = ();

    #! Sample data rows, one value per column, redacted unless redaction is disabled
    list<list<auto>> samples = ();

    #! The number of formulas in the sheet
    int formula_count = 0;

    #! Findings about the sheet
    list<hash<TabularProfileFinding>> findings = ();
}

#! The profile of a workbook or text file
/** @since %DataProvider 3.9
*/
public hashdecl TabularWorkbookProfile {
    #! The source format
    string format;

    #! The sheet profiles, in workbook order
    list<hash<TabularSheetProfile>> sheets = ();

    #! Named ranges by name
    hash<string, string> named_ranges = {};

    #! The text format of a delimited text file
    *hash<TabularTextFormat> text_format;
}

#! Deterministically profiles spreadsheets and delimited text files
/** Spreadsheets that people maintain by hand rarely start with a clean header in row 1: they have title rows and
    merged banners, totals rows, blank-row gaps, dates and numbers stored as text in a local format, and identifiers
    with leading zeros.  This class reads the raw cells of a workbook, supplied by a format reader as a
    @ref TabularWorkbookGrid, and describes how the data is laid out so that a reader can be configured correctly and
    the remaining questions can be asked precisely.

    The profile is computed from the cells alone, without any model, so the same file always produces the same
    profile.

    For each sheet the profile identifies:
    - the header row, the title rows above it, and the data region below it
    - totals and subtotal rows and blank-row gaps, which are excluded from type inference
    - each column's inferred type with a confidence and redacted counter-examples
    - dates stored as text with their pattern, numbers stored as text in a local format, and leading-zero identifiers

    Finding codes:
    - \c ambiguous_date_order: dates stored as text could be day-first or month-first
    - \c two_values: a text column holds only two words (letters only, at least four cells) that are not a
      known yes/no pair, such as good/bad; the detail lists them (redacted unless redaction is disabled) - it
      may be a yes/no column
    - \c blank_row_gap: empty rows inside the data region
    - \c dates_as_text: a column holds dates stored as text
    - \c decimal_comma_numbers: a column holds numbers stored as text with a decimal comma
    - \c duplicate_header: two columns have the same header
    - \c empty_header: a column has data but no header
    - \c formulas: the sheet has formulas; the detail lists the functions used
    - \c header_row_uncertain: another row can be the header row as well; the row is the proposed header row, and the
      detail gives the candidates (see @ref tabular_profiler_header_uncertain "Uncertain Header Rows")
    - \c hidden_sheet: the sheet is hidden
    - \c leading_zero_identifiers: a column holds digit strings with leading zeros
    - \c merged_cells_in_data: merged cells overlap the data region
    - \c mixed_types: a column's values do not all match its inferred type
    - \c multi_row_header: the header has two rows, a row of group names over the row of the column names (see
      @ref tabular_profiler_header_rows "Headers of Two Rows"); the detail is the \c first and \c last row
    - \c no_header_row: no header row was found
    - \c partial_profile: the sheet has more rows than were read
    - \c title_rows: rows above the header hold titles or banners
    - \c totals_row: a row holds totals or subtotals: its first cell with content is a totals label
      (@ref isTotalsLabel()), or one of its formulas totals the rows above it in its own column
      (@ref isTotalsFormula()); a formula across its own row, such as a line total, does not make a totals row
    - \c wide_period_columns: several columns are periods such as weeks, months, or dates, a layout that is usually
      unpivoted into rows

    @anchor tabular_profiler_header_rows
    @par Headers of Two Rows
    A sheet often names its columns over two rows: a group name, often merged over several columns, over the
    column's own name, for example \c "Menge" over \c "bestätigt" and \c "offen".  The header is reported as two
    rows (@ref TabularSheetProfile::header_rows "TabularSheetProfile::header_rows", with the finding
    \c multi_row_header) when the row directly above the row of the column names holds only labels within the
    columns of the header (text or a whole number such as a year; no note or key/value label, which ends with
    \c ":" or holds \c ": "), and:
    - a merged range in it spans two or more columns of the header, but not all of them, or
    - one of its cells is merged down into the row of the column names, or
    - its labels are sparse: fewer than the column names, each over a column name, and at least one over the next
      column name too, whose cell in the row is empty
    .
    A merged range over every column of the header is a title (\c title_rows), as is a row with a merge over
    several columns from the first column of the header whose merges and labels leave a column of the header
    without a group (such as a title merged over the first columns, also beside another merged label; so also a
    group over the first columns beside a column without a group name), a row of labels without a merge that
    starts in the first column (such as a key/value line), a row of a label for each column (such as column
    numbers) and a label over the last column only (such as a report date).  A merged range without a value is
    formatting only.  When the header row is found, the cells of a row with content of its own that are merged
    down from a row above count as cells of the row, so that a row of column names under names merged down from
    the group row is the header.  A row above the group row is a title row, also when a name merged down from it
    into the row of the column names is part of a column's header.

    Each column's header (@ref TabularColumnProfile::header "TabularColumnProfile::header") is then the cells of
    the two rows in its column joined from the top with one space: the value of a merged cell counts for every column
    that it spans, and a value merged down appears once, so \c "Menge" merged over two columns over
    \c "bestätigt" and \c "offen" gives \c "Menge bestätigt" and \c "Menge offen".  A group label that is not
    merged applies only to its own column, so that a reader that does not see merged ranges reproduces these headers
    only by carrying a group name right over the empty cells of its row.  The merged ranges that cover the header
    are reported in @ref TabularSheetProfile::header_merged "TabularSheetProfile::header_merged", so that a reader
    can choose how group names apply.  A header row given in the
    @ref TabularProfileOptions::header_row "header_row" option is one row.

    @anchor tabular_profiler_header_uncertain
    @par Uncertain Header Rows
    The header row is found from rows of labels.  A header can also hold years, week numbers, days or dates, as in
    a shift plan with the columns \c "Name", \c 1, \c 2 and \c 3; such a row cannot be told from a data row with
    certainty.  The finding \c header_row_uncertain reports it.  Only the leading
    @ref TabularProfileOptions::header_search_rows "header_search_rows" rows are searched, and the last row with content
    is never a candidate.

    What the sheet's header row is:
    - a row above the found header row has a cell in every column that the header row fills (the first of these
      columns can be empty in it) and at least two cells: the found header row stays the header row and is the proposal,
      and the row above it is only reported.
    - the same, but all of this holds: the next row with content under the found header row is labels too, the found
      header row has no row of group names, and a row above it holds a series of periods after a label.  The first such
      row is the header row and the proposal, and the found one is only reported.  Numbers over an empty first cell can
      as well be column numbers over the names, so they never take its place.
    - no header row is found, and the first row with more than one cell holds periods: that row is only the proposal.
      The sheet has no header row, \c no_header_row is reported too, and every row is data.
    .
    A row holds periods when it has labels (or an empty first cell) followed by at least two periods of one kind and
    nothing else: numbers from 1 to 53, years from 1900 to 2100, or dates, each after the one before it (or the number 1
    again after the end of a month or a year).  They are a series if there are at least @ref MinPeriodSeries of them in
    equal steps, such as 1, 2, 3, or 2024, 2025, 2026, or days, weeks or months one after the other (the same day of each
    month); 1 again counts as one step.

    The finding's row is the proposed header row; its detail has the key \c rows with the 1-based rows of the
    candidates, the proposal first and the others from the top, at most @ref MaxHeaderCandidates, and the key
    \c count with the number of all candidates.  It has no cell values.  A row of group names is no candidate.  To
    decide, profile the sheet again with the @ref TabularProfileOptions::header_row "header_row" option set to one of
    the rows or to 0 for no header row; then this finding is not reported.

    @anchor tabular_profiler_encoding
    @par Character Encoding
    A sheet is profiled in any default encoding of the process, also when its text holds characters that this
    encoding cannot represent, such as \c "—", \c "✓" or CJK text in a process whose default encoding is
    \c ISO-8859-1: the profiler handles text as \c UTF-8, and the text that the profile reports (header labels, the
    values of yes/no and two-value columns, currencies, samples and counter-examples) is \c UTF-8 text, or the cell
    value itself where it is reported unredacted.

    The text of a binary cell is its bytes read as \c UTF-8 if they are valid \c UTF-8, otherwise read in the default
    encoding of the process; only bytes that are not valid \c UTF-8 and that the default encoding cannot read either
    are written as their hex digits in angle brackets, as in \c "\<fffe\>" for \c \<fffe\>: in practice in a
    process whose default encoding is \c UTF-8, as \c ISO-8859-1 reads every byte.

    In a process whose default encoding is \c UTF-8, the profiler keys its own hashes by the text of the header labels
    and of the values of a column (to find duplicate headers and yes/no columns), and a hash key cannot hold a NUL
    character: a header label or a text or binary cell that holds one raises \c HASH-KEY-ERROR there.  In a process
    whose default encoding is not \c UTF-8, the text is keyed by the hex digits of its bytes, so such text is
    profiled.

    A hash key is held in the default encoding of the process.  The only cell text that the profile holds as hash keys
    are the reported empty markers, which come from a fixed vocabulary; a marker that the default encoding cannot
    represent is reported under its Unicode code points (see
    @ref TabularColumnProfile::empty_markers "TabularColumnProfile::empty_markers").  The keys of
    @ref TabularWorkbookProfile::named_ranges "TabularWorkbookProfile::named_ranges" are the names of the ranges as the
    grid gives them, and @ref gridFromHash() gives the formulas and the references of the named ranges as \c UTF-8
    text.

    @par Example
    @code{.py}
hash<TabularWorkbookProfile> profile = TabularProfiler::profile(<TabularWorkbookGrid>{
    "format": "csv",
    "sheets": (<TabularSheetGrid>{
        "name": "orders",
        "rows": (("PO", "Qty", "Ship date"), ("PO-1", "5", "10.10.2026"), ("PO-2", "7", "24.10.2026")),
    },),
});
# profile.sheets[0].columns[2].type == "date", .date_format == "DD.MM.YYYY"
    @endcode

    @since %DataProvider 3.9
*/
public class TabularProfiler {
    public {
        #! Labels of totals rows in common languages
        /** A row whose first cell with content is text matching this regular expression (without regard to case,
            with Unicode support) is a totals row; see @ref isTotalsRow()

            @since %DataProvider 3.9
        */
        const TotalsRegex = "^\\s*(grand\\s+total|sub\\s*-?\\s*total|total|totals|sum|summe|gesamt|zwischensumme"
            "|celkem|mezisou[cč]et|spolu|razem|suma|totale|totaal|итого|всього|합계|소계|合計|小計|总计|小计)\\b";

        #! Formula functions that aggregate the rows above a totals row
        /** Matched against formula text without the leading \c "=" and without regard to case; see
            @ref isTotalsFormula()

            @since %DataProvider 3.9
        */
        const TotalsFormulaRegex = "^\\s*(SUM|SUBTOTAL|AGGREGATE)\\s*\\(";

        #! Text that stands for a missing value in spreadsheets and exported data
        /** Reported in @ref TabularColumnProfile::empty_markers "TabularColumnProfile::empty_markers" when a cell's
            trimmed text is exactly one of these values; the vocabulary is fixed, so the reported markers never
            contain data from the file.  Case variants are listed explicitly.

            @since %DataProvider 3.9
        */
        const EmptyMarkers = (
            # not applicable / not available
            "n/a", "N/A", "N/a", "n.a.", "N.A.", "na", "NA", "n.v.", "N.V.", "k.A.", "k. A.", "K.A.", "n.d.", "N.D.",
            # dashes
            "-", "--", "---", "—", "–", "-/-",
            # null and none
            "null", "NULL", "Null", "nil", "NIL", "none", "None", "NONE", "(none)", "(blank)", "(empty)", "empty",
            "unknown", "Unknown", "UNKNOWN",
            # to be determined / announced
            "TBD", "tbd", "TBA", "tba", "TBC", "tbc",
            # placeholders
            "?", "??", "???", ".", "..", "...", "…", "*", "#",
            # spreadsheet error values written as text
            "#N/A", "#NA", "#N/V", "#NV", "#NULL!", "#REF!", "#VALUE!", "#DIV/0!", "#NUM!", "#NAME?",
        );
    }

    private {
        #! @ref TotalsRegex compiled once: a pattern given as text is compiled at every match
        /** The pattern is read as the UTF-8 text of the source, which the default encoding of the process need not
            be (issue #6666)
        */
        static Regex totals_label_regex(TotalsRegex, RE_Caseless | RE_Unicode);

        #! @ref TotalsFormulaRegex compiled once
        static Regex totals_formula_regex(TotalsFormulaRegex, RE_Caseless);

        #! An A1 cell reference: its column letters and row number
        static Regex cell_ref_regex("^\\s*\\$?([A-Za-z]{1,3})\\$?([1-9][0-9]*)\\s*$");

        #! The cell ranges of a formula that are not qualified by a sheet name: the first column and row, and the
        #! last column and row of each
        static Regex cell_range_regex("(?<![A-Za-z0-9_.!'$])\\$?([A-Za-z]{1,3})\\$?([0-9]+):\\$?([A-Za-z]{1,3})"
            "\\$?([0-9]+)", RE_Global);

        #! ISO 4217 codes recognized as currencies around numbers stored as text
        const CurrencyCodes = (
            "EUR", "USD", "GBP", "CHF", "JPY", "CNY", "CZK", "PLN", "HUF", "SEK", "NOK", "DKK", "RON", "BGN",
            "HRK", "RUB", "UAH", "TRY", "CAD", "AUD", "NZD", "INR", "BRL", "MXN", "ZAR", "KRW", "SGD", "HKD", "TWD",
            "ILS", "AED", "SAR",
        );

        #! @ref CurrencyCodes for quick lookups
        const CurrencyCodeSet = map {$1: True}, CurrencyCodes;

        #! @ref EmptyMarkers for quick lookups, keyed by the hex digits of their UTF-8 bytes
        /** A hash key is held in the encoding of the process, which need not represent every marker (\c "—" in
            ISO-8859-1): the markers are looked up by their UTF-8 bytes, so that the module loads and matches them in
            any process encoding (issue #6663)
        */
        const EmptyMarkerSet = map {TabularProfiler::getEmptyMarkerKey($1): True}, EmptyMarkers;

        #! The length in characters of the longest of the @ref EmptyMarkers
        const MaxEmptyMarkerLength = max(map $1.length(), EmptyMarkers);

        #! The ellipsis that ends a truncated redacted value, as UTF-8 text
        const Ellipsis = "…";

        #! Header labels that name periods
        const PeriodHeaderRegex = "^\\s*(W(K|eek)?\\s*\\d{1,2}|KW\\s*\\d{1,2}|Q[1-4]|\\d{4}[-/]\\d{1,2}|\\d{1,2}[-/]\\d{4}"
            "|jan(uary)?|feb(ruary)?|mar(ch)?|apr(il)?|may|june?|july?|aug(ust)?|sep(tember)?|oct(ober)?"
            "|nov(ember)?|dec(ember)?)(\\s+\\d{2,4})?\\s*$";

        #! The minimum number of period headers reported as wide period columns
        const MinPeriodColumns = 4;

        #! The numbers after which a row of numbered periods can start with 1 again: months, days and weeks
        const PeriodEnds = (12, 28, 29, 30, 31, 52, 53);

        #! The minimum number of periods in equal steps for which a row takes the place of the found header row
        /** @since %DataProvider 3.80
        */
        const MinPeriodSeries = 3;

        #! The maximum number of rows listed by the finding \c header_row_uncertain
        /** @since %DataProvider 3.80
        */
        const MaxHeaderCandidates = 5;

        #! Values longer than this are truncated when redacted
        const MaxRedactedLength = 24;
    }

    #! Returns the key of a text in @ref EmptyMarkerSet as the hex digits of its UTF-8 bytes (issue #6663)
    private static string getEmptyMarkerKey(string text) {
        return binary(text.encoding() == "UTF-8" ? text : convert_encoding(text, "UTF-8")).toHex();
    }

    #! Returns the text of a cell as UTF-8 text
    /** A binary cell is read by binaryText(); any other value is converted to UTF-8 (issue #6666).  A spreadsheet stores
        every number as a float: its text is the number with up to 15 significant digits, \c 2026 and not \c 2026.0
        (issue #10487)
    */
    private static string cellText(auto value) {
        switch (value.typeCode()) {
            case NT_BINARY:
                return binaryText(value);
            case NT_FLOAT:
                return DataProvider::floatToNumber(value).toString("UTF-8");
        }
        return value.toString("UTF-8");
    }

    #! Returns the text of a binary cell as UTF-8 text
    /** Its bytes read as UTF-8 if they are valid UTF-8, otherwise read in the default encoding of the process, and
        otherwise its hex digits in angle brackets, as in \c "\<fffe\>", so that profiling a cell never raises an
        exception (see @ref tabular_profiler_encoding)
    */
    private static string binaryText(binary value) {
        string rv = binary_to_string(value, "UTF-8");
        if (rv.isEncodingValid()) {
            return rv;
        }
        string enc = get_default_encoding();
        if (enc != "UTF-8") {
            try {
                rv = convert_encoding(binary_to_string(value, enc), "UTF-8");
                if (rv.isEncodingValid()) {
                    return rv;
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "ENCODING-CONVERSION-ERROR" && ex.err != "INVALID-ENCODING") {
                    rethrow;
                }
            }
        }
        return sprintf("<%s>", value.toHex());
    }

    #! Returns the key of a UTF-8 text in a hash of the profiler's own
    /** A hash key is held in the default encoding of the process: when it is not UTF-8, the text is keyed by the hex
        digits of its UTF-8 bytes, so that text that this encoding cannot represent can be a key (issue #6666)

        @param text the text, in UTF-8
        @param utf8 True if the default encoding of the process is UTF-8, in which case the key is the text itself
    */
    private static string getDataKey(string text, bool utf8) {
        return utf8 ? text : binary(text).toHex();
    }

    #! Returns the UTF-8 text of a key given by getDataKey()
    private static string getDataText(string key, bool utf8) {
        return utf8 ? key : binary_to_string(parse_hex_string(key), "UTF-8");
    }

    #! Returns the key of an empty marker in the reported counts
    /** The marker as written if the default encoding of the process can represent it, otherwise its Unicode code
        points, as in \c "U+2014" (see @ref TabularColumnProfile::empty_markers "TabularColumnProfile::empty_markers")

        @param marker the marker, in UTF-8
    */
    private static string getEmptyMarkerReportKey(string marker) {
        try {
            return convert_encoding(marker, get_default_encoding());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "ENCODING-CONVERSION-ERROR") {
                rethrow;
            }
        }
        list<string> code_points = ();
        int len = marker.length();
        for (int i = 0; i < len; ++i) {
            code_points += sprintf("U+%04X", marker.getUnicode(i));
        }
        return code_points.join(" ");
    }

    #! Profiles a workbook or text file
    /** @param grid the raw cells, from a format reader
        @param opts profile options

        @return the profile

        @throw TABULAR-PROFILE-ERROR the @c header_row option is negative
    */
    static hash<TabularWorkbookProfile> profile(hash<TabularWorkbookGrid> grid, *hash<TabularProfileOptions> opts) {
        hash<TabularProfileOptions> options = opts ?? <TabularProfileOptions>{};
        if (options.header_row < 0) {
            throw "TABULAR-PROFILE-ERROR", sprintf("header_row must be a 1-based row number or 0 for none; got %d",
                options.header_row);
        }
        hash<TabularWorkbookProfile> rv({
            "format": grid.format,
            "named_ranges": grid.named_ranges,
            "text_format": grid.text_format,
        });
        foreach hash<TabularSheetGrid> sheet in (grid.sheets) {
            rv.sheets += profileSheet(sheet, options);
        }
        return rv;
    }

    #! Converts an untyped grid, such as one returned by a Java reader, to a @ref TabularWorkbookGrid
    /** @param grid a hash with the keys of @ref TabularWorkbookGrid; sheets, merged ranges, and the text format are
        plain hashes, and rows are plain lists

        @return the typed grid
    */
    static hash<TabularWorkbookGrid> gridFromHash(hash<auto> grid) {
        hash<TabularWorkbookGrid> rv({
            "format": grid.format,
        });
        foreach hash<auto> sheet in (grid.sheets) {
            hash<TabularSheetGrid> s({
                "name": sheet.name,
                "hidden": sheet.hidden ?? False,
                "row_count": sheet.row_count,
            });
            foreach auto row in (sheet.rows) {
                list<auto> values = row ?? ();
                push s.rows, values;
            }
            foreach hash<auto> range in (sheet.merged) {
                s.merged += cast<hash<TabularCellRange>>(range{"first_row", "last_row", "first_col", "last_col"});
            }
            # text is kept in UTF-8, which the default encoding of the process need not be (issue #6666)
            map s.formulas{$1.key} = $1.value.toString("UTF-8"), sheet.formulas.pairIterator();
            rv.sheets += s;
        }
        map rv.named_ranges{$1.key} = $1.value.toString("UTF-8"), grid.named_ranges.pairIterator();
        if (grid.text_format) {
            rv.text_format = cast<hash<TabularTextFormat>>(grid.text_format);
        }
        return rv;
    }

    #! Classifies one cell value
    /** @param value the cell value

        @return \c type (\c "empty", \c "string", \c "int", \c "number", \c "date", or \c "bool"), \c text (True if
        the value is a string), and for strings \c date_format, \c number_format, \c leading_zero, and the day and
        month components \c d1 and \c d2 of a day/month date
    */
    static hash<auto> classify(auto value) {
        switch (value.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return {"type": "empty"};
            case NT_BOOLEAN:
                return {"type": "bool"};
            case NT_INT:
                return {"type": "int"};
            case NT_FLOAT:
            case NT_NUMBER:
                return {"type": value == value.toInt() ? "int" : "number"};
            case NT_DATE:
                return {"type": "date"};
            case NT_STRING:
                return classifyString(value);
        }
        return {"type": "string"};
    }

    #! Returns the column letter of a 0-based column index
    /** @param col the 0-based column index

        @return the column letter, for example \c "A" for 0 and \c "AA" for 26
    */
    static string columnLetter(int col) {
        string rv;
        ++col;
        while (col > 0) {
            int rem = (col - 1) % 26;
            rv = chr(65 + rem) + rv;
            col = (col - 1) / 26;
        }
        return rv;
    }

    #! Returns True if a value labels a totals row
    /** A totals row is labelled by its first cell with content; this method tells whether that value is a totals
        label, such as \c "Total", \c "Summe" or \c "Celkem" (@ref TotalsRegex).

        @param value the value of the first cell with content in the row

        @return True if the value is text that labels a totals or subtotals row

        @par Example:
        @code{.py}
bool totals = TabularProfiler::isTotalsLabel("Grand total"); # True
        @endcode

        @see @ref isTotalsFormula() for the other way a row is recognized as a totals row

        @since %DataProvider 3.9
    */
    static bool isTotalsLabel(auto value) {
        return value.typeCode() == NT_STRING && totals_label_regex.match(value);
    }

    #! Returns True if a formula makes its cell a total of the rows above it
    /** A formula marks a totals row when it is a \c SUM, \c SUBTOTAL or \c AGGREGATE (@ref TotalsFormulaRegex) with
        a cell range argument that includes the formula's own column and ends above the formula's row, as in
        \c B10 holding \c SUM(B2:B9) or \c SUBTOTAL(9,B2:B9).

        A \c SUM across its own row, such as a line total \c D3 holding \c SUM(B3:C3), and a \c SUM of another column
        or another sheet do not total the rows above; the row is a data row.

        This rule is used both when a sheet is profiled and when its records are read with their formulas, so a
        totals row is recognized the same way at design time and at run time.

        @param ref the A1 reference of the cell holding the formula, for example \c "B10"; \c "$" markers are allowed
        @param formula the formula text, with or without the leading \c "="

        @return True if the formula totals the rows above it in its own column

        @throw TABULAR-PROFILE-ERROR \a ref is not an A1 cell reference

        @par Example:
        @code{.py}
bool totals = TabularProfiler::isTotalsFormula("B10", "SUM(B2:B9)"); # True
bool line_total = TabularProfiler::isTotalsFormula("D3", "SUM(B3:C3)"); # False
        @endcode

        @see
        - @ref hasTotalsFormula() for the formulas of a row
        - @ref isTotalsLabel() for the other way a row is recognized as a totals row

        @since %DataProvider 3.9
    */
    static bool isTotalsFormula(string ref, string formula) {
        *list<*string> cell = cell_ref_regex.extractGroups(ref);
        if (!cell) {
            throw "TABULAR-PROFILE-ERROR", sprintf("%y is not an A1 cell reference", ref);
        }
        int col = columnIndex(cell[0]);
        int row = cell[1].toInt();
        formula =~ s/^\s*=//;
        if (!totals_formula_regex.match(formula)) {
            return False;
        }
        # each range gives four strings: the first column and row, and the last column and row
        list<*string> parts = cell_range_regex.extractGroups(formula) ?? ();
        @assert(!(parts.size() % 4));
        for (int i = 0; i < parts.size(); i += 4) {
            int c1 = columnIndex(parts[i]);
            int c2 = columnIndex(parts[i + 2]);
            int r2 = max(parts[i + 1].toInt(), parts[i + 3].toInt());
            if (col >= min(c1, c2) && col <= max(c1, c2) && r2 < row) {
                return True;
            }
        }
        return False;
    }

    #! Returns True if one of the formulas of a row makes it a totals row
    /** @param formulas the formulas of the cells of one row, keyed by A1 cell reference, as in
        @ref TabularSheetGrid::formulas "TabularSheetGrid::formulas" and the formula field of a record read with its
        formulas

        @return True if one of the formulas totals the rows above it in its own column (see @ref isTotalsFormula())

        @throw TABULAR-PROFILE-ERROR a key is not an A1 cell reference

        @since %DataProvider 3.9
    */
    static bool hasTotalsFormula(*hash<string, string> formulas) {
        foreach hash<auto> i in (formulas.pairIterator()) {
            if (isTotalsFormula(i.key, i.value)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the 0-based column index of a column letter, for example 0 for \c "A" and 26 for \c "AA"
    private static int columnIndex(string letter) {
        int rv = 0;
        for (int i = 0; i < letter.size(); ++i) {
            # the letters are ASCII: one byte each
            rv = rv * 26 + (ord(letter, i) & ~0x20) - 64;
        }
        return rv - 1;
    }

    #! Redacts a value to its shape: letters become \c x or \c X and digits \c 9
    /** @param value the value

        @return the redacted value; @ref NOTHING and booleans are returned unchanged
    */
    static auto redact(auto value) {
        switch (value.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_BOOLEAN:
                return value;
            case NT_DATE:
                return "9999-99-99";
        }
        # a spreadsheet stores whole numbers as floats; they are classified and redacted as integers
        # the value is redacted as UTF-8 text, which the default encoding of the process need not be (issue #6666)
        string str = (inlist(value.typeCode(), (NT_FLOAT, NT_NUMBER)) && value == value.toInt())
            ? value.toInt().toString("UTF-8")
            : cellText(value);
        int len = str.length();
        if (!len) {
            # an empty value is redacted to no value
            return;
        }
        # an empty UTF-8 string, so that the characters are added without a conversion
        string rv = str.substr(0, 0);
        for (int i = 0; i < len; ++i) {
            if (i == MaxRedactedLength) {
                rv += Ellipsis;
                break;
            }
            string c = str[i];
            if (c =~ /^[0-9]$/) {
                rv += "9";
            } else if (c =~ /^\p{Lu}$/u) {
                rv += "X";
            } else if (c =~ /^\p{L}$/u) {
                rv += "x";
            } else {
                rv += c;
            }
        }
        return rv;
    }

    #! Classifies a string cell value
    private static hash<auto> classifyString(string value) {
        string s = trim(value);
        if (!s.val()) {
            return {"type": "empty"};
        }
        # an amount or rate: a number with a currency, "%", parentheses or a trailing minus
        *hash<auto> amount = parseAmount(s);
        if (amount) {
            hash<auto> number = classifyString(amount.number);
            if (number.type == "int" || number.type == "number") {
                return {
                    "type": "number",
                    "text": True,
                    "number_format": number.number_format,
                    "amount": amount - "number",
                };
            }
        }
        # every number and date starts with a digit or a sign
        if (s !~ /^[0-9+-]/) {
            return s =~ /^(true|false)$/i ? {"type": "bool", "text": True} : {"type": "string", "text": True};
        }
        if (s =~ /^[+-]?[0-9]+$/) {
            if (s =~ /^[+-]?0[0-9]/) {
                return {"type": "string", "text": True, "leading_zero": True};
            }
            return {"type": "int", "text": True};
        }
        if (s =~ /^[+-]?[0-9]+\.[0-9]+$/ || s =~ /^[+-]?[0-9]{1,3}(,[0-9]{3})+(\.[0-9]+)?$/) {
            return {"type": "number", "text": True, "number_format": "decimal_point"};
        }
        if (s =~ /^[+-]?[0-9]+,[0-9]+$/ || s =~ /^[+-]?[0-9]{1,3}(\.[0-9]{3})+(,[0-9]+)?$/
            || s =~ /^[+-]?[0-9]{1,3}( [0-9]{3})+(,[0-9]+)?$/) {
            return {"type": "number", "text": True, "number_format": "decimal_comma"};
        }
        if (s =~ /^[0-9]{4}-[0-9]{2}-[0-9]{2}([ T][0-9]{2}:[0-9]{2}(:[0-9]{2})?)?$/) {
            return {"type": "date", "text": True, "date_format": "YYYY-MM-DD"};
        }
        *list<*string> parts = (s =~ x/^([0-9]{1,2})([.\/-])([0-9]{1,2})[.\/-]([0-9]{4})$/);
        if (parts) {
            return {
                "type": "date",
                "text": True,
                "separator": parts[1],
                "d1": parts[0].toInt(),
                "d2": parts[2].toInt(),
            };
        }
        return {"type": "string", "text": True};
    }

    #! Splits a number written with amount or rate parts into the parts and the number
    /** Follows the number mask shapes \c "(...)", a trailing \c "-", one currency symbol (Unicode \c Sc) or
        ISO 4217 code before or after the number, and \c "%"

        @return the parts and the remaining \c number text, or @ref NOTHING if the text has none of these parts
    */
    private static *hash<auto> parseAmount(string s) {
        # a minus is "-" or U+2212 MINUS SIGN; the patterns give it by its code point, so that the text is matched in
        # any encoding: a replace() of the sign would convert it to the encoding of the text, which need not
        # represent it (issue #6666)
        hash<auto> rv;
        if (s =~ /^\(.*\)$/u) {
            rv.parentheses = True;
            s = trim(s.substr(1, -1));
        } else if (s =~ /[0-9%\p{Sc}A-Z ][-\x{2212}]$/u && s !~ /^[-\x{2212}]/u) {
            rv.trailing_minus = True;
            s = trim(s.substr(0, -1));
        }
        string sign;
        if (s =~ /^[-+\x{2212}]/u) {
            sign = s[0];
            s = trim(s.substr(1));
        }
        # a currency before the number
        *list<*string> pre = (s =~ x/^(\p{Sc}|[A-Z]{3})( *)(.*)$/u);
        if (pre && (pre[0] !~ /^[A-Z]{3}$/ || CurrencyCodeSet{pre[0]})) {
            rv.currency = convert_encoding(pre[0], "UTF-8");
            rv.currency_position = "before";
            rv.currency_space = pre[1].val();
            s = convert_encoding(pre[2], "UTF-8");
            if (!sign && s =~ /^[-+\x{2212}]/u) {
                sign = s[0];
                s = trim(s.substr(1));
            }
        }
        # a currency after the number, then "%"
        if (s =~ /\s*%$/) {
            rv.percent = True;
            s = trim(s.substr(0, -1));
        }
        if (!rv.currency) {
            *list<*string> post = (s =~ x/^(.*?)( *)(\p{Sc}|[A-Z]{3})$/u);
            if (post && (post[2] !~ /^[A-Z]{3}$/ || CurrencyCodeSet{post[2]})) {
                rv.currency = convert_encoding(post[2], "UTF-8");
                rv.currency_position = "after";
                rv.currency_space = post[1].val();
                s = convert_encoding(post[0], "UTF-8");
            }
        }
        if (!rv) {
            return;
        }
        # negative at most once, and the rest must be the number itself
        if (sign && (rv.parentheses || rv.trailing_minus)) {
            return;
        }
        if (s !~ /^[0-9]/ || (rv.currency && rv.percent)) {
            return;
        }
        rv.number = s;
        return rv;
    }

    #! Profiles one sheet
    private static hash<TabularSheetProfile> profileSheet(hash<TabularSheetGrid> sheet,
            hash<TabularProfileOptions> options) {
        list<list<auto>> rows = sheet.rows;
        int read_rows = rows.size();
        # each cell is classified once; the passes below read the cell types
        list<list<string>> types = ();
        foreach list<auto> row in (rows) {
            list<string> row_types = (map classify($1).type, row) ?? ();
            push types, row_types;
        }
        hash<TabularSheetProfile> rv({
            "name": sheet.name,
            "hidden": sheet.hidden,
            "row_count": sheet.row_count ?? read_rows,
            "formula_count": sheet.formulas.size(),
        });
        if (sheet.hidden) {
            rv.findings += <TabularProfileFinding>{"code": "hidden_sheet"};
        }
        if (sheet.row_count > read_rows) {
            rv.findings += <TabularProfileFinding>{
                "code": "partial_profile",
                "detail": read_rows,
            };
        }
        if (sheet.formulas) {
            rv.findings += <TabularProfileFinding>{
                "code": "formulas",
                "detail": formulaFunctions(sheet.formulas),
            };
        }

        # the index of the last row with content
        int last_row = -1;
        for (int r = read_rows - 1; r >= 0; --r) {
            if (nonEmptyCount(types[r])) {
                last_row = r;
                break;
            }
        }
        if (last_row < 0) {
            return rv;
        }

        # the header row the caller gave (0: none), else the one found
        *int header;
        # the rows that can be the header row, the proposal first, if it is uncertain
        list<int> candidates = ();
        if (exists options.header_row) {
            if (options.header_row > 0) {
                header = options.header_row - 1;
            }
        } else {
            header = findHeaderRow(types, last_row, options.header_search_rows, sheet.merged);
            candidates = findHeaderCandidates(rows, types, last_row, options.header_search_rows, sheet.merged, header);
            # without a header row, the proposal is only reported: a row that may be data is never taken as the header
            if (exists header && candidates) {
                header = candidates[0];
            }
        }
        # the 0-based row of group names over the row of the column names, if the header has two rows; a header row
        # that the caller gave is one row
        *int group;
        int first_data;
        if (exists header) {
            rv.header_row = header + 1;
            first_data = header + 1;
            # a header of two rows, for a header row that was found
            if (!exists options.header_row) {
                group = findGroupRow(rows, types, header, sheet.merged);
            }
            int first_header = group ?? header;
            if (exists group) {
                rv.header_rows = <TabularRowRange>{"first": group + 1, "last": header + 1};
                rv.findings += <TabularProfileFinding>{
                    "code": "multi_row_header",
                    "row": group + 1,
                    "detail": {"first": group + 1, "last": header + 1},
                };
            }
            foreach hash<TabularCellRange> range in (sheet.merged) {
                if (range.last_row >= first_header && range.first_row <= header) {
                    rv.header_merged += <TabularCellRange>{
                        "first_row": range.first_row + 1,
                        "last_row": range.last_row + 1,
                        "first_col": range.first_col + 1,
                        "last_col": range.last_col + 1,
                    };
                }
            }
            # the rows with content above the header; a header row the caller gave below every row with content
            # has every row with content above it
            int title_end = min(first_header, last_row + 1);
            for (int r = 0; r < title_end; ++r) {
                if (nonEmptyCount(types[r])) {
                    rv.title_rows += r + 1;
                }
            }
            if (rv.title_rows) {
                rv.findings += <TabularProfileFinding>{
                    "code": "title_rows",
                    "detail": rv.title_rows,
                };
            }
            if (candidates) {
                rv.findings += makeHeaderUncertain(candidates);
            }
            # below every row with content: no data and no column
            if (header > last_row) {
                return rv;
            }
        } else {
            # the caller said the sheet has none
            if (!exists options.header_row) {
                rv.findings += <TabularProfileFinding>{"code": "no_header_row"};
            }
            if (candidates) {
                rv.findings += makeHeaderUncertain(candidates);
            }
            first_data = 0;
            while (!nonEmptyCount(types[first_data])) {
                ++first_data;
            }
        }

        # the columns: every column with a header or data
        int last_col = -1;
        for (int r = group ?? header ?? first_data; r <= last_row; ++r) {
            int width = lastNonEmptyIndex(types[r]);
            if (width > last_col) {
                last_col = width;
            }
        }
        int first_col = last_col;
        for (int r = group ?? header ?? first_data; r <= last_row; ++r) {
            *int first = firstNonEmptyIndex(types[r]);
            if (exists first && first < first_col) {
                first_col = first;
            }
        }
        if (first_data <= last_row) {
            rv.data_region = <TabularCellRange>{
                "first_row": first_data + 1,
                "last_row": last_row + 1,
                "first_col": first_col + 1,
                "last_col": last_col + 1,
            };
        }

        # data rows, totals rows, and blank-row gaps
        list<int> data_rows = ();
        *int gap_start;
        for (int r = first_data; r <= last_row; ++r) {
            if (!nonEmptyCount(types[r])) {
                if (!exists gap_start) {
                    gap_start = r;
                }
                continue;
            }
            if (exists gap_start) {
                rv.blank_row_gaps += {"first_row": gap_start + 1, "last_row": r};
                rv.findings += <TabularProfileFinding>{
                    "code": "blank_row_gap",
                    "row": gap_start + 1,
                    "detail": r - gap_start,
                };
                remove gap_start;
            }
            if (isTotalsRow(rows[r], types[r], r, sheet.formulas)) {
                rv.totals_rows += r + 1;
                rv.findings += <TabularProfileFinding>{"code": "totals_row", "row": r + 1};
                continue;
            }
            data_rows += r;
        }

        # merged cells overlapping the data region
        foreach hash<TabularCellRange> range in (sheet.merged) {
            if (range.last_row >= first_data && range.first_row <= last_row) {
                rv.findings += <TabularProfileFinding>{
                    "code": "merged_cells_in_data",
                    "row": range.first_row + 1,
                    "col": range.first_col + 1,
                    "detail": sprintf("%s%d:%s%d", columnLetter(range.first_col), range.first_row + 1,
                        columnLetter(range.last_col), range.last_row + 1),
                };
            }
        }

        # columns
        # text is handled as UTF-8 and keyed by getDataKey(), as the default encoding of the process need not
        # represent it (issue #6666)
        bool utf8 = get_default_encoding() == "UTF-8";
        hash<string, int> header_seen = {};
        int period_headers = 0;
        for (int c = first_col; c <= last_col; ++c) {
            *string label;
            if (exists header) {
                # a period is a column name, also under a group name
                auto cell = rows[header][c];
                string cell_type = types[header][c] ?? "empty";
                if (cell_type != "empty") {
                    label = trim(cellText(cell));
                    if (cell_type == "date" || regex(label, PeriodHeaderRegex, RE_Caseless)) {
                        ++period_headers;
                    }
                }
                if (exists group) {
                    label = joinHeader(rows, types, group, header, c, sheet.merged);
                }
            }
            hash<TabularColumnProfile> column = profileColumn(rows, types, data_rows, c, label, options, utf8);
            if (exists header) {
                if (!exists label) {
                    if (column.non_empty) {
                        rv.findings += <TabularProfileFinding>{"code": "empty_header", "col": c + 1};
                    }
                } else {
                    string key = getDataKey(label.lwr(), utf8);
                    if (header_seen{key}) {
                        rv.findings += <TabularProfileFinding>{
                            "code": "duplicate_header",
                            "col": c + 1,
                            "detail": label,
                        };
                    } else {
                        header_seen{key} = c + 1;
                    }
                }
            }
            rv.findings += columnFindings(column);
            rv.columns += column;
        }
        if (period_headers >= MinPeriodColumns) {
            rv.findings += <TabularProfileFinding>{
                "code": "wide_period_columns",
                "row": header + 1,
                "detail": period_headers,
            };
        }

        # samples
        foreach int r in (data_rows) {
            if (rv.samples.size() >= options.sample_rows) {
                break;
            }
            list<auto> sample = ();
            for (int c = first_col; c <= last_col; ++c) {
                auto value = rows[r][c];
                if (value.typeCode() == NT_STRING) {
                    value = trim(value);
                }
                sample += options.redact ? redact(value) : value;
            }
            rv.samples += (sample,);
        }
        return rv;
    }

    #! Returns the 0-based header row, if one is found
    /** The header is the first row, among the leading rows, whose cells are all labels (text that is not a
        number, date, or boolean), that is at least half as wide as the widest of the leading rows, and whose next
        row with content is data rather than more labels; a key/value line such as \c "Supplier: ACME" above the
        real header is therefore not taken as the header.  When every leading row is labels, as in a sheet of text
        columns, the first label row as wide as the widest row is the header.
    */
    private static *int findHeaderRow(list<list<string>> types, int last_row, int search_rows,
            list<hash<TabularCellRange>> merged) {
        int limit = search_rows < last_row ? search_rows : last_row;
        int widest = 0;
        for (int r = 0; r <= limit; ++r) {
            int width = headerWidth(types, r, merged);
            if (width > widest) {
                widest = width;
            }
        }
        int min_width = widest < 2 ? widest : 2;
        *int fallback;
        for (int r = 0; r < limit; ++r) {
            int width = headerWidth(types, r, merged);
            if (width < min_width || width * 2 < widest || !isLabelRow(types[r])) {
                continue;
            }
            if (!exists fallback && width == widest) {
                fallback = r;
            }
            if (hasDataBelow(types, r, last_row)) {
                return r;
            }
        }
        return fallback;
    }

    #! Returns True if the next row with content under a row is data rather than more labels
    private static bool hasDataBelow(list<list<string>> types, int r, int last_row) {
        for (int n = r + 1; n <= last_row; ++n) {
            if (nonEmptyCount(types[n])) {
                return !isLabelRow(types[n]);
            }
        }
        return False;
    }

    #! Returns the 0-based rows that can be the header row, the proposal first, or none if the header row is certain
    /** See @ref tabular_profiler_header_uncertain "Uncertain Header Rows"

        @param rows the cell values by 0-based row
        @param types the cell types by 0-based row
        @param last_row the 0-based last row with content
        @param search_rows the number of leading rows searched
        @param merged the merged ranges of the sheet, 0-based
        @param header the 0-based header row found by findHeaderRow(), if any
    */
    private static list<int> findHeaderCandidates(list<list<auto>> rows, list<list<string>> types, int last_row,
            int search_rows, list<hash<TabularCellRange>> merged, *int header) {
        if (!exists header) {
            int limit = min(search_rows, last_row);
            for (int r = 0; r < limit; ++r) {
                if (nonEmptyCount(types[r]) > 1) {
                    return isPeriodRow(rows[r], types[r]) ? (r,) : ();
                }
            }
            return ();
        }
        # the columns that the header row fills, with the names merged down into it
        list<int> columns = filledColumns(types, header, merged);
        *int group = findGroupRow(rows, types, header, merged);
        list<int> others = ();
        for (int r = 0; r < header; ++r) {
            if (r !== group && nonEmptyCount(types[r]) > 1
                && !(select columns, $# && (types[r][$1] ?? "empty") == "empty")) {
                others += r;
            }
        }
        if (!others) {
            return ();
        }
        int proposal = header;
        # a header of two rows stays as it is found, with its group names
        if (!exists group && !hasDataBelow(types, header, last_row)) {
            # numbers over an empty first cell can as well be column numbers over the names: the found row stays
            *int period = (select others, (types[$1][0] ?? "empty") != "empty"
                && isPeriodRow(rows[$1], types[$1], True))[0];
            if (exists period) {
                proposal = period;
            }
        }
        return (proposal,) + (select others + header, $1 != proposal);
    }

    #! Returns the finding for an uncertain header row
    /** @param candidates the 0-based candidates, the proposal first
    */
    private static hash<TabularProfileFinding> makeHeaderUncertain(list<int> candidates) {
        return <TabularProfileFinding>{
            "code": "header_row_uncertain",
            "row": candidates[0] + 1,
            "detail": {
                "rows": (map $1 + 1, candidates[0..MaxHeaderCandidates - 1]),
                "count": candidates.size(),
            },
        };
    }

    #! Returns True if a row holds labels or an empty first cell, and then at least two rising periods of one kind
    /** @param series if only a series counts: at least @ref MinPeriodSeries periods in equal steps
    */
    private static bool isPeriodRow(list<auto> row, list<string> row_types, *bool series) {
        int last = lastNonEmptyIndex(row_types);
        int first = 0;
        while (first <= last && (row_types[first] == "string" || (!first && row_types[first] == "empty"))) {
            ++first;
        }
        if (!first || last - first < 1) {
            return False;
        }
        # a date written as text can have the day or the month first: one of the two orders has to rise
        list<hash<auto>> periods = ();
        for (int c = first; c <= last; ++c) {
            *hash<auto> period = getPeriod(row[c], row_types[c]);
            if (!period || (periods && period.kind != periods[0].kind)) {
                return False;
            }
            push periods, period;
        }
        return isRising((map $1.key, periods), series) || isRising((map $1.alternative, periods), series);
    }

    #! Returns True if each period is after the one before it, or is 1 again after the end of a month or a year
    /** @param series if there have to be at least @ref MinPeriodSeries periods, and the steps have to be equal: 1 after
        the end of a month or a year is a step of 1, and dates can also each be one month after the one before
    */
    private static bool isRising(list<*int> order, *bool series) {
        if (!exists order[0] || (series && order.size() < MinPeriodSeries)) {
            return False;
        }
        *int first_step;
        # each has to hold for the whole series
        bool equal = True;
        bool months = True;
        for (int i = 1; i < order.size(); ++i) {
            if (!exists order[i]) {
                return False;
            }
            int step = order[i] == 1 && inlist(order[i - 1], PeriodEnds) ? 1 : order[i] - order[i - 1];
            first_step = first_step ?? step;
            equal = equal && step == first_step;
            months = months && 1970-01-01Z + seconds(order[i - 1]) + 1M == 1970-01-01Z + seconds(order[i]);
            if (step <= 0 || (series && !equal && !months)) {
                return False;
            }
        }
        return True;
    }

    #! Returns the kind of a period and the numbers that order it, or nothing if the cell is no period
    /** @return \c kind, \c key and \c alternative: the order with the day first and with the month first if a date
        written as text can have both (without the one that gives no month), otherwise the same number
    */
    private static *hash<auto> getPeriod(auto value, string type) {
        if (type == "int") {
            int number = value.typeCode() == NT_STRING ? trim(value).toInt() : value.toInt();
            if (number >= 1 && number <= 53) {
                return {"kind": "number", "key": number, "alternative": number};
            }
            if (number >= 1900 && number <= 2100) {
                return {"kind": "year", "key": number, "alternative": number};
            }
            return;
        }
        if (type != "date") {
            return;
        }
        if (value.typeCode() == NT_DATE) {
            int key = getSeconds(value.format("YYYYMMDDHHmmSS"));
            return {"kind": "date", "key": key, "alternative": key};
        }
        string text = trim(value);
        if (*list<*string> parts = (text =~ x/^([0-9]{1,2})[.\/-]([0-9]{1,2})[.\/-]([0-9]{4})$/)) {
            int first = parts[0].toInt();
            int second = parts[1].toInt();
            return {
                "kind": "date",
                "key": second >= 1 && second <= 12 ? getSeconds(sprintf("%s%02d%02d", parts[2], second, first))
                    : NOTHING,
                "alternative": first >= 1 && first <= 12 ? getSeconds(sprintf("%s%02d%02d", parts[2], first, second))
                    : NOTHING,
            };
        }
        # YYYY-MM-DD with an optional time
        text =~ s/[^0-9]//g;
        int key = getSeconds(text);
        return {"kind": "date", "key": key, "alternative": key};
    }

    #! Returns a date and time as seconds since 1970 on one scale for all dates, without a time zone
    /** A cell can hold a date that does not exist, such as \c 30.02.2026, so no date value is made of it

        @param digits YYYYMMDD, and HHmmSS or a part of it
    */
    private static int getSeconds(string digits) {
        digits = (digits + "000000").substr(0, 14);
        int month = digits.substr(4, 2).toInt();
        # the year starts in March, so that the leap day is its last day
        int year = digits.substr(0, 4).toInt() - (month < 3 ? 1 : 0);
        int days = year * 365 + year / 4 - year / 100 + year / 400 + (((month + 9) % 12) * 153 + 2) / 5
            + digits.substr(6, 2).toInt() - 719469;
        return ((days * 24 + digits.substr(8, 2).toInt()) * 60 + digits.substr(10, 2).toInt()) * 60
            + digits.substr(12, 2).toInt();
    }

    #! Returns the number of cells of a row with content: its non-empty cells and, if it has any, its cells that a
    #! merged cell of a row above covers, as a name merged down from a row of group names (qore#7751)
    private static int headerWidth(list<list<string>> types, int r, list<hash<TabularCellRange>> merged) {
        return filledColumns(types, r, merged).size();
    }

    #! Returns the 0-based columns of the cells that headerWidth() counts, in order
    private static list<int> filledColumns(list<list<string>> types, int r, list<hash<TabularCellRange>> merged) {
        # a row without cells of its own, such as a row that a banner covers, is no header row
        if (!nonEmptyCount(types[r])) {
            return ();
        }
        # by column: merged ranges can overlap
        list<auto> filled = map $1 != "empty", types[r];
        foreach hash<TabularCellRange> range in (merged) {
            if (range.first_row < r && range.last_row >= r
                && (types[range.first_row][range.first_col] ?? "empty") != "empty") {
                for (int c = range.first_col; c <= range.last_col; ++c) {
                    filled[c] = True;
                }
            }
        }
        return (map $#, filled, $1) ?? ();
    }

    #! Returns the 0-based row of group names directly above the 0-based header row, if the header has two rows
    /** See @ref tabular_profiler_header_rows "Headers of Two Rows"

        @param rows the cell values by 0-based row
        @param types the cell types by 0-based row
        @param header the 0-based row of the column names
        @param merged the merged ranges of the sheet, 0-based
    */
    private static *int findGroupRow(list<list<auto>> rows, list<list<string>> types, int header,
            list<hash<TabularCellRange>> merged) {
        int g = header - 1;
        if (g < 0 || !nonEmptyCount(types[g]) || !isGroupLabelRow(rows, types[g], g)) {
            return;
        }
        # the columns of the header: its column names, and the cells merged down into it from a row above
        *int first = firstNonEmptyIndex(types[header]);
        int last = lastNonEmptyIndex(types[header]);
        bool merged_down = False;
        # merged ranges without a value, such as the empty corner of a crosstab, are formatting only
        list<hash<TabularCellRange>> valued = select merged,
            (types[$1.first_row][$1.first_col] ?? "empty") != "empty";
        foreach hash<TabularCellRange> range in (valued) {
            if (range.first_row < header && range.last_row >= header) {
                if (range.first_row == g) {
                    merged_down = True;
                }
                if (!exists first || range.first_col < first) {
                    first = range.first_col;
                }
                if (range.last_col > last) {
                    last = range.last_col;
                }
            }
        }
        if (!exists first) {
            return;
        }
        # every label of the group row is over the header
        *int first_label = firstNonEmptyIndex(types[g]);
        if (first_label < first || lastNonEmptyIndex(types[g]) > last) {
            return;
        }
        # the merges of the group row over several columns of its row only
        list<hash<TabularCellRange>> row_merges = select valued,
            $1.first_row == g && $1.last_row == g && $1.last_col > $1.first_col;
        # a label in the first column of the header that is merged over several columns, such as a title merged over
        # the first columns, is a title, unless the row's merges and labels cover every column of the header, as
        # group names over all of the columns do
        foreach hash<TabularCellRange> range in (row_merges) {
            if (range.first_col <= first && range.last_col >= first) {
                for (int c = first; c <= last; ++c) {
                    if ((types[g][c] ?? "empty") != "empty") {
                        continue;
                    }
                    bool covered = False;
                    foreach hash<TabularCellRange> cover in (valued) {
                        if (cover.first_row == g && cover.first_col <= c
                            && cover.last_col >= c) {
                            covered = True;
                            break;
                        }
                    }
                    if (!covered) {
                        return;
                    }
                }
                break;
            }
        }
        int labels = nonEmptyCount(types[g]);
        bool group_merge = False;
        foreach hash<TabularCellRange> range in (row_merges) {
            # a merge over every column of the header is a title
            if (range.first_col <= first && range.last_col >= last) {
                return;
            }
            if (range.first_col >= first && range.last_col <= last) {
                group_merge = True;
            }
        }
        if (group_merge || merged_down) {
            return g;
        }
        # sparse labels after a first column without a group, each over a column name, and at least one over two
        # columns: the cell right of it is empty, over a column name; a row of a label for each column, such as
        # column numbers, or a single label over the last column, such as a report date, is a title row
        if (labels >= nonEmptyCount(types[header]) || first_label == first) {
            return;
        }
        bool spans = False;
        for (int c = 0; c < types[g].size(); ++c) {
            if (types[g][c] == "empty") {
                continue;
            }
            if ((types[header][c] ?? "empty") == "empty") {
                return;
            }
            if ((types[g][c + 1] ?? "empty") == "empty" && (types[header][c + 1] ?? "empty") != "empty") {
                spans = True;
            }
        }
        return spans ? g : NOTHING;
    }

    #! Returns the header of a column of a header of two rows: its cells joined from the top with one space
    /** The value of a merged cell counts for every column that it spans, and a value merged down appears once

        @param rows the cell values by 0-based row
        @param types the cell types by 0-based row
        @param group the 0-based row of group names
        @param header the 0-based row of the column names
        @param c the 0-based column
        @param merged the merged ranges of the sheet, 0-based

        @return the joined header, or nothing if the column's header cells are empty
    */
    private static *string joinHeader(list<list<auto>> rows, list<list<string>> types, int group, int header, int c,
            list<hash<TabularCellRange>> merged) {
        list<string> parts = ();
        for (int r = group; r <= header; ++r) {
            int vr = r;
            int vc = c;
            bool skip = False;
            foreach hash<TabularCellRange> range in (merged) {
                if (r >= range.first_row && r <= range.last_row && c >= range.first_col && c <= range.last_col) {
                    # a value merged down from a row above appears once: in the first row of the header, and only if
                    # it is merged down into the row of the column names, unlike a banner that ends in the group row
                    if (range.first_row < r && (r > group || range.last_row < header)) {
                        skip = True;
                    } else {
                        vr = range.first_row;
                        vc = range.first_col;
                    }
                    break;
                }
            }
            if (skip || (types[vr][vc] ?? "empty") == "empty") {
                continue;
            }
            parts += trim(cellText(rows[vr][vc]));
        }
        return parts ? join(" ", parts) : NOTHING;
    }

    #! Returns True if every non-empty cell of a row can be a group name: text or a whole number such as a year, and
    #! no text that is a note or a key/value label (it ends with \c ":" or holds \c ": ")
    private static bool isGroupLabelRow(list<list<auto>> rows, list<string> row_types, int r) {
        for (int c = 0; c < row_types.size(); ++c) {
            switch (row_types[c]) {
                case "empty":
                case "int":
                    break;
                case "string": {
                    string text = trim(cellText(rows[r][c]));
                    if (text =~ /:$/ || text =~ /: /) {
                        return False;
                    }
                    break;
                }
                default:
                    return False;
            }
        }
        return True;
    }

    #! Returns True if every non-empty cell in the row is a label
    private static bool isLabelRow(*list<string> row) {
        foreach string type in (row) {
            if (type != "empty" && type != "string") {
                return False;
            }
        }
        return True;
    }

    #! The yes/no pairs a column of text is recognized by: each true value and its false value, in lower case
    /** As UTF-8 text, which the default encoding of the process need not be (issue #6666)
    */
    const BoolPairs = (
        ("true", "false"), ("yes", "no"), ("y", "n"), ("t", "f"), ("on", "off"), ("ja", "nein"),
        ("oui", "non"), ("si", "no"), ("sí", "no"), ("ano", "ne"), ("áno", "nie"), ("tak", "nie"),
        ("wahr", "falsch"), ("✓", "✗"), ("✔", "✘"), ("☑", "☐"),
    );

    #! The values that mark a yes in a column whose other cells are empty, as UTF-8 text
    const BoolMarks = ("x", "✓", "✔", "☑");

    #! Recognizes a yes/no column from its distinct values
    /** @param spellings the distinct non-empty values in lower case, each with its spellings and their counts, keyed
        by getDataKey()
        @param empty the number of empty cells
        @param utf8 True if the default encoding of the process is UTF-8

        @return @c bool_true, @c bool_false and @c empty_is_false, or nothing
    */
    private static *hash<auto> boolColumn(hash<string, hash<string, int>> spellings, int empty, bool utf8) {
        list<string> value_keys = keys spellings;
        # the values are compared in UTF-8 with the pairs and the marks, which the encoding of the process need not
        # represent (a comparison converts to the encoding of its first operand, and "✓" has no ISO-8859-1 form;
        # issues #6663 and #6666); a match is mapped back to the key of the value in the spellings
        list<string> values = map getDataText($1, utf8), value_keys;
        # the most frequent way the file writes a value
        code written = string sub (string key) {
            string rv;
            int n = -1;
            foreach hash<auto> i in (spellings{key}.pairIterator()) {
                if (i.value > n) {
                    rv = i.key;
                    n = i.value;
                }
            }
            return getDataText(rv, utf8);
        };
        code key_of = *string sub (string word) {
            foreach string v in (values) {
                if (v == word) {
                    return value_keys[$#];
                }
            }
        };
        if (values.size() == 1 && empty && inlist(values[0], BoolMarks)) {
            return {"bool_true": (written(value_keys[0]),), "bool_false": (), "empty_is_false": True};
        }
        foreach list<auto> pair in (BoolPairs) {
            # both values, or one of them, but nothing else
            if (values.size() <= 2 && !(select values, !inlist($1, pair))) {
                if (values.size() == 1 && !empty) {
                    # one value and no other: not enough to call it yes/no
                    return;
                }
                *string yes = key_of(pair[0]);
                *string no = key_of(pair[1]);
                return {
                    "bool_true": yes ? (written(yes),) : (),
                    "bool_false": no ? (written(no),) : (),
                    "empty_is_false": False,
                };
            }
        }
    }

    #! Profiles one column of the data rows
    private static hash<TabularColumnProfile> profileColumn(list<list<auto>> rows, list<list<string>> types,
            list<int> data_rows, int col,
            *string label, hash<TabularProfileOptions> options, bool utf8) {
        hash<TabularColumnProfile> rv({
            "index": col + 1,
            "letter": columnLetter(col),
            "header": label,
            "type": "empty",
        });
        hash<string, int> counts = {};
        # day/month components of day/month dates stored as text
        bool first_over_12;
        bool second_over_12;
        *string date_separator;
        bool iso_dates;
        bool decimal_comma;
        bool decimal_point;
        # amount and rate parts of numbers stored as text
        *hash<TabularAmountFormat> amount_format;
        # the currencies, keyed by getDataKey()
        hash<string, int> currencies = {};
        # the distinct text values, for yes/no columns: lower case -> spelling -> count, keyed by getDataKey(); up to
        # a few only
        hash<string, hash<string, int>> spellings = {};
        bool many_values;
        # cells with text from the fixed empty-marker vocabulary, keyed by getEmptyMarkerKey()
        hash<string, int> empty_markers = {};
        foreach int r in (data_rows) {
            if ((types[r][col] ?? "empty") == "empty") {
                ++rv.empty;
                continue;
            }
            if (rows[r][col].typeCode() == NT_STRING) {
                string text = trim(rows[r][col]);
                if (text.length() <= MaxEmptyMarkerLength) {
                    string key = getEmptyMarkerKey(text);
                    if (EmptyMarkerSet{key}) {
                        ++empty_markers{key};
                    }
                }
            }
            hash<auto> cls = classify(rows[r][col]);
            ++rv.non_empty;
            if (!many_values && (cls.type == "string" || cls.type == "bool")) {
                # the text as UTF-8 (a binary cell by binaryText()); toString() gives it in a UTF-8 process,
                # without an argument to look up
                string v = trim(rows[r][col].typeCode() == NT_BINARY
                    ? binaryText(rows[r][col])
                    : (utf8 ? rows[r][col].toString() : rows[r][col].toString("UTF-8")));
                if (v.length() <= 40) {
                    # keyed by the text itself in a UTF-8 process, without a call for the common case
                    if (utf8) {
                        ++spellings{v.lwr()}{v};
                    } else {
                        ++spellings{getDataKey(v.lwr(), False)}{getDataKey(v, False)};
                    }
                }
                if (spellings.size() > 2) {
                    many_values = True;
                }
            } else if (cls.type != "string" && cls.type != "bool") {
                many_values = True;
            }
            ++counts{cls.type};
            if (cls.leading_zero) {
                rv.leading_zeros = True;
            }
            if (cls.type == "date" && cls.text) {
                rv.dates_as_text = True;
                if (cls.date_format) {
                    iso_dates = True;
                } else {
                    date_separator = cls.separator;
                    if (cls.d1 > 12) {
                        first_over_12 = True;
                    }
                    if (cls.d2 > 12) {
                        second_over_12 = True;
                    }
                }
            }
            if (cls.number_format == "decimal_comma") {
                decimal_comma = True;
            } else if (cls.number_format == "decimal_point") {
                decimal_point = True;
            }
            if (cls.amount) {
                if (!amount_format) {
                    amount_format = <TabularAmountFormat>{};
                }
                if (cls.amount.currency) {
                    ++currencies{utf8 ? cls.amount.currency : getDataKey(cls.amount.currency, False)};
                    if (!amount_format.currency_position) {
                        amount_format.currency_position = cls.amount.currency_position;
                        amount_format.currency_space = cls.amount.currency_space;
                    }
                }
                map amount_format{$1} = True, ("percent", "parentheses", "trailing_minus"), cls.amount{$1};
            }
        }
        if (empty_markers) {
            # each marker as written, or as its code points when the encoding of the process cannot represent it
            hash<string, int> reported = {};
            foreach hash<auto> i in (empty_markers.pairIterator()) {
                reported{getEmptyMarkerReportKey(binary_to_string(parse_hex_string(i.key), "UTF-8"))} = i.value;
            }
            rv.empty_markers = reported;
        }
        if (!rv.non_empty) {
            return rv;
        }

        # numbers include integers; leading-zero identifiers keep a column of digit strings a string column
        int numeric = (counts.int ?? 0) + (counts.number ?? 0);
        string type;
        int matching;
        if (counts.number && numeric * 2 > rv.non_empty) {
            type = "number";
            matching = numeric;
        } else {
            foreach hash<auto> i in (counts.pairIterator()) {
                if (i.value > matching) {
                    type = i.key;
                    matching = i.value;
                }
            }
        }
        rv.type = type;
        rv.confidence = matching.toFloat() / rv.non_empty;

        # a yes/no column written as text: a known pair, or a mark with empty cells
        if (!many_values && spellings && (type == "string" || type == "bool")) {
            *hash<auto> yes_no = boolColumn(spellings, rv.empty, utf8);
            if (yes_no) {
                rv.type = "bool";
                rv.confidence = 1.0;
                rv += yes_no;
            } else if (spellings.size() == 2 && type == "string" && rv.non_empty >= 4
                    && !(select keys spellings, getDataText($1, utf8) !~ /^\p{L}[\p{L} ]{0,19}$/u)) {
                # two words, neither a known pair, such as good/bad or pass/fail: maybe yes/no, but which is yes
                # is the user's to say; identifiers and codes with digits are not candidates
                rv.two_values = map options.redact ? redact($1) : $1,
                    (map getDataText((keys spellings{$1})[0], utf8), keys spellings);
            }
        }

        if (rv.dates_as_text && type == "date") {
            if (iso_dates && !date_separator) {
                rv.date_format = "YYYY-MM-DD";
            } else if (date_separator) {
                if (first_over_12 && !second_over_12) {
                    rv.date_format = sprintf("DD%sMM%sYYYY", date_separator, date_separator);
                } else if (second_over_12 && !first_over_12) {
                    rv.date_format = sprintf("MM%sDD%sYYYY", date_separator, date_separator);
                }
            }
        }
        if (decimal_comma) {
            rv.number_format = "decimal_comma";
        } else if (decimal_point) {
            rv.number_format = "decimal_point";
        }
        if (amount_format && rv.type == "number") {
            # the most frequent currency
            int n;
            foreach hash<auto> i in (currencies.pairIterator()) {
                if (i.value > n) {
                    amount_format.currency = getDataText(i.key, utf8);
                    n = i.value;
                }
            }
            rv.amount_format = amount_format;
        }

        # counter-examples
        foreach int r in (data_rows) {
            if (rv.counter_examples.size() >= options.max_counter_examples) {
                break;
            }
            auto value = rows[r][col];
            string cell_type = types[r][col] ?? "empty";
            if (cell_type == "empty" || cell_type == type || (type == "number" && cell_type == "int")) {
                continue;
            }
            if (value.typeCode() == NT_STRING) {
                value = trim(value);
            }
            rv.counter_examples += {
                "row": r + 1,
                "value": options.redact ? redact(value) : value,
            };
        }
        return rv;
    }

    #! Returns the findings for one column
    private static list<hash<TabularProfileFinding>> columnFindings(hash<TabularColumnProfile> column) {
        list<hash<TabularProfileFinding>> rv = ();
        if (column.confidence < 1.0 && column.type != "empty") {
            rv += <TabularProfileFinding>{
                "code": "mixed_types",
                "col": column.index,
                "detail": column.type,
            };
        }
        if (column.dates_as_text && column.type == "date") {
            rv += <TabularProfileFinding>{
                "code": "dates_as_text",
                "col": column.index,
                "detail": column.date_format,
            };
            if (!column.date_format) {
                rv += <TabularProfileFinding>{"code": "ambiguous_date_order", "col": column.index};
            }
        }
        if (column.number_format == "decimal_comma") {
            rv += <TabularProfileFinding>{"code": "decimal_comma_numbers", "col": column.index};
        }
        if (column.leading_zeros) {
            rv += <TabularProfileFinding>{"code": "leading_zero_identifiers", "col": column.index};
        }
        if (column.two_values) {
            rv += <TabularProfileFinding>{"code": "two_values", "col": column.index, "detail": column.two_values};
        }
        return rv;
    }

    #! Returns True if the row holds totals or subtotals
    private static bool isTotalsRow(list<auto> row, list<string> row_types, int r, hash<string, string> formulas) {
        foreach auto cell in (row) {
            if (row_types[$#] == "empty") {
                continue;
            }
            # the first cell with content labels the row
            if (isTotalsLabel(cell)) {
                return True;
            }
            break;
        }
        int c = 0;
        foreach auto cell in (row) {
            string ref = columnLetter(c) + (r + 1);
            *string formula = formulas{ref};
            if (formula && isTotalsFormula(ref, formula)) {
                return True;
            }
            ++c;
        }
        return False;
    }

    #! Returns the sorted, unique function names used in formulas
    private static list<string> formulaFunctions(hash<string, string> formulas) {
        hash<string, bool> names = {};
        foreach string formula in (formulas.iterator()) {
            foreach string name in (formula =~ x/([A-Za-z][A-Za-z0-9.]*)\s*\(/g) {
                names{name.upr()} = True;
            }
        }
        return sort(keys names);
    }

    #! Returns the number of non-empty cells in a row
    private static int nonEmptyCount(*list<string> row) {
        int rv = 0;
        foreach string type in (row) {
            if (type != "empty") {
                ++rv;
            }
        }
        return rv;
    }

    #! Returns the 0-based index of the last non-empty cell in a row, or -1
    private static int lastNonEmptyIndex(*list<string> row) {
        for (int c = row.size() - 1; c >= 0; --c) {
            if (row[c] != "empty") {
                return c;
            }
        }
        return -1;
    }

    #! Returns the 0-based index of the first non-empty cell in a row
    private static *int firstNonEmptyIndex(*list<string> row) {
        int c = 0;
        foreach string type in (row) {
            if (type != "empty") {
                return c;
            }
            ++c;
        }
    }
}
}
