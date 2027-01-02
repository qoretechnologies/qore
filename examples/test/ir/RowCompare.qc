# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! compares the output of a test program row by row with the expected one
/** A row is a line "row <name>" and the lines after it up to the next one; in an output without such lines every line
    is a row of its own, and its name is its first word.
*/
class RowCompare {
    public {
        #! the most differences that are reported
        const MaxDiffs = 20;
    }

    #! returns the names and the texts of the rows of an output, in their order
    static list<hash<string, string>> getRows(string out) {
        list<hash<string, string>> rows = ();
        bool marked = out =~ /^row /m;
        foreach string line in (out.split("\n")) {
            if (!marked) {
                rows += {"name": line.split(" ")[0] ?? "", "text": line};
                continue;
            }
            *string name = (line =~ x/^row (\w+)$/)[0];
            if (name) {
                rows += {"name": name, "text": ""};
                continue;
            }
            if (rows) {
                rows[rows.size() - 1].text += line + "\n";
            } else {
                rows += {"name": "", "text": line + "\n"};
            }
        }
        return rows;
    }

    #! returns a description of each row that differs
    /** @param expected the output of the AST interpreter
        @param actual the output to compare
        @param open the names of the rows that are known to differ: each has the expected text or the one that \a other
        gives, and no third one
        @param other returns the known other text of a row for its expected one; required with \a open
    */
    static list<string> getDiffs(string expected, string actual, *string open, *code<string(string)> other) {
        @assert(!open.val() || other);
        list<hash<string, string>> exp = RowCompare::getRows(expected);
        list<hash<string, string>> act = RowCompare::getRows(actual);
        list<string> diffs = ();
        if (exp.size() != act.size()) {
            diffs += sprintf("%d rows expected, got %d", exp.size(), act.size());
        }
        for (int i = 0; i < min(exp.size(), act.size()) && diffs.size() < MaxDiffs; ++i) {
            if (exp[i].name != act[i].name) {
                diffs += sprintf("row %d: expected %y, got %y", i + 1, exp[i].name, act[i].name);
                break;
            }
            if (exp[i].text === act[i].text) {
                continue;
            }
            if (exp[i].name.val() && open.val() && exp[i].name.regex(open)) {
                string known = other(exp[i].text);
                if (known !== act[i].text) {
                    diffs += sprintf("row %d (%s): expected %y or %y, got %y", i + 1, exp[i].name, exp[i].text, known,
                        act[i].text);
                }
                continue;
            }
            diffs += sprintf("row %d (%s): expected %y, got %y", i + 1, exp[i].name, exp[i].text, act[i].text);
        }
        return diffs;
    }

    #! returns the text of a row with its first two lines in the other order
    static string swapFirstLines(string text) {
        int second = text.find("\n") + 1;
        int third = text.find("\n", second) + 1;
        @assert(second > 0 && third > second);
        return text.substr(second, third - second) + text.substr(0, second) + text.substr(third);
    }

    #! returns the text of a row of one line with an empty list or hash as its last field
    static string emptyLastField(string text) {
        int pos = text.rfind(" | ") + 3;
        string start = text.substr(pos, 1);
        @assert(pos > 2 && (start == "(" || start == "{"));
        return text.substr(0, pos) + (start == "(" ? "()" : "{}");
    }

    #! returns the names of the rows that match \a open and never differ, which need no exception any more
    static list<string> getClosed(string expected, string actual, string open) {
        list<hash<string, string>> exp = RowCompare::getRows(expected);
        list<hash<string, string>> act = RowCompare::getRows(actual);
        hash<string, bool> equal;
        for (int i = 0; i < min(exp.size(), act.size()); ++i) {
            string name = exp[i].name;
            if (name.val() && name.regex(open)) {
                equal{name} = (equal{name} ?? True) && exp[i].text === act[i].text;
            }
        }
        return map $1.key, equal.pairIterator(), $1.value;
    }
}
