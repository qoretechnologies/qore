/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    gen-zero-row-groups-fixture.cpp Copyright 2026 Qore Technologies, s.r.o.
    MIT License

    Generates zero_row_groups.parquet, which parquet-read-api.qtest reads: a valid Parquet file with a
    three-column schema and zero row groups (num_row_groups == 0), matching what external writers such as
    Apache Arrow / Parquet or Spark emit for an empty table.  DataFrame::readParquet() must return an empty
    DataFrame with the projected schema rather than passing an empty row-group list to Arrow's
    FileReader::ReadRowGroups() (which fails with "row group -1" on Arrow <= 19.0.0; qore#8500).

    Its columns are "id" (int64 / Parquet INT64), "name" (utf8 / Parquet BYTE_ARRAY), and "score" (float64 /
    Parquet DOUBLE), with zero row groups.

    build: c++ -std=c++20 -o gen-zero-row-groups-fixture gen-zero-row-groups-fixture.cpp $(pkg-config --cflags --libs parquet arrow)
    usage: ./gen-zero-row-groups-fixture <output-dir>
*/

#include <arrow/api.h>
#include <arrow/io/file.h>
#include <parquet/arrow/writer.h>

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <output-dir>" << std::endl;
        return 1;
    }

    auto schema = arrow::schema({
        arrow::field("id", arrow::int64()),
        arrow::field("name", arrow::utf8()),
        arrow::field("score", arrow::float64()),
    });

    std::string path = std::string(argv[1]) + "/zero_row_groups.parquet";
    auto out = arrow::io::FileOutputStream::Open(path);
    if (!out.ok()) {
        std::cerr << out.status().ToString() << std::endl;
        return 1;
    }

    auto writer_res = parquet::arrow::FileWriter::Open(*schema, arrow::default_memory_pool(), *out);
    if (!writer_res.ok()) {
        std::cerr << path << ": " << writer_res.status().ToString() << std::endl;
        return 1;
    }

    arrow::Status st = (*writer_res)->Close();
    if (st.ok()) {
        st = (*out)->Close();
    }
    if (!st.ok()) {
        std::cerr << path << ": " << st.ToString() << std::endl;
        return 1;
    }
    return 0;
}
