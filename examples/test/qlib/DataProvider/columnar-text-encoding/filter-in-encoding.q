#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# helper of ColumnarTextEncoding.qtest: run with a default encoding of its own (--charset); it filters columns of texts
# by a number and prints the IDs of the rows found; "no dataframe" if there is no dataframe module

%modern

%requires DataProvider

%try-module dataframe
%define NoDataframe
%endtry

%ifdef NoDataframe
printf("no dataframe\n");
%else
printf("default %s\n", get_default_encoding());
# texts that ISO-8859-1 or US-ASCII cannot represent are UTF-8 in a column
string pound = binary_to_string(<c2a335>, "UTF-8");
string cjk = binary_to_string(<e697a5e69cac>, "UTF-8");
hash<string, list<string>> columns = {
    "numbers": ("5", "7", "5.0", "4"),
    "pound": ("5", pound, "5.0", "7"),
    "cjk": ("5", cjk, "7", "5.0"),
};
foreach hash<auto> i in (columns.pairIterator()) {
    DataFrame::DataFrame df({"id": (0, 1, 2, 3), "text": i.value});
    foreach string op in ("==", ">") {
        hash<DataProviderExpression> exp = <DataProviderExpression>{
            "exp": op,
            "args": (<DataProviderFieldReference>{"field": "text"}, 5),
        };
        auto found = ColumnarExpressionFilter::filterBufferColumns(df.toColumnarResult(), exp).getColumn("id");
        printf("%s %s 5: %y %y\n", i.key, op,
            (map int($1.id), ColumnarExpressionFilter::filterDataFrame(df, exp).toRecords()) ?? (),
            (map int($1), found.typeCode() == NT_LIST ? found : found.toList()) ?? ());
    }
}
%endif
