#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the parts that the split APIs give for strings in the generic UTF-16 and UTF-32 encodings, with and without
# a little-endian byte order mark, so that generic-utf-split-paths.qtest can check that every execution mode and qcc
# give the same parts (qore#8762)

%modern

const FeffUtf8 = "\xef\xbb\xbf";
const FffeUtf8 = "\xef\xbf\xbe";

const Encodings = (
    # sym: a separator whose code unit has the same bytes in both byte orders (U+2C2C: 2C 2C; U+10100: 00 01 01 00)
    {"gen": "UTF-16", "le": "UTF-16LE", "le_bom": <fffe>, "sym": "Ⱜ"},
    {"gen": "UTF-32", "le": "UTF-32LE", "le_bom": <fffe0000>, "sym": "\U00010100"},
);

string sub describe(list<string> parts) {
    return foldl $1 + " " + $2, (map get_encoding($1) + ":" + binary(convert_encoding($1, "UTF-8")).toHex(), parts);
}

sub show(string label, string s, string sep) {
    printf("%s split: %d %s\n", label, s.split(sep).size(), describe(s.split(sep)));
    printf("%s fsplit: %d %s\n", label, split(sep, s).size(), describe(split(sep, s)));
    list<string> iparts = map $1, s.splitString(sep);
    printf("%s splitString: %d %s\n", label, iparts.size(), describe(iparts));
}

foreach hash<auto> e in (Encodings) {
    foreach string sep in ((",", e.sym)) {
        string text = "a" + sep + FeffUtf8 + "b" + sep + FffeUtf8 + "c";
        string sep_name = sep == "," ? "comma" : "sym";
        show(sprintf("%s no-BOM %s", e.gen, sep_name), convert_encoding(text, e.gen), sep);
        show(sprintf("%s LE-BOM %s", e.gen, sep_name),
            (e.le_bom + binary(convert_encoding(text, e.le))).toString(e.gen), sep);
    }
}
