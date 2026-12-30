/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_parquet.cpp

    Parquet I/O via Apache Arrow

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_DataFrame.h"
#include "df_atomic_file.h"

#include <qore/QoreSandboxManager.h>

#include <arrow/api.h>
#include <arrow/io/api.h>
#include <arrow/ipc/api.h>
#include <arrow/util/compression.h>
#include <arrow/util/decimal.h>
#include <arrow/util/float16.h>
#include <parquet/arrow/reader.h>
#include <parquet/arrow/writer.h>
#include <parquet/parquet_version.h>
#include <parquet/properties.h>
#include <parquet/statistics.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <ctime>
#include <exception>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace QoreDataFrameNS {

//! Opens a Parquet file for reading with O_CLOEXEC and moves the descriptor off 0-2 (qore#8639)
/** O_NONBLOCK changes nothing for a regular file.  The open of a named pipe would wait for a writer, although a pipe
    cannot be read as a Parquet file, whose metadata is at its end
*/
static int openParquetReadFd(const std::string& path, ExceptionSink* xsink) {
    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef _WIN32
    flags |= _O_BINARY;
#else
    flags |= O_NONBLOCK;
#endif
    int fd;
    do {
#ifdef _WIN32
        fd = ::_open(path.c_str(), flags, 0);
#else
        fd = ::open(path.c_str(), flags, 0);
#endif
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open Parquet file for reading '%s': %s", path.c_str(), std::strerror(errno));
        return -1;
    }
    fd = q_move_from_standard_descriptor(fd);
    if (fd < 0) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open Parquet file for reading '%s': %s", path.c_str(), std::strerror(errno));
        return -1;
    }
    return fd;
}

//! returns the Arrow memory pool that the module allocates every Arrow and Parquet buffer from
/** This is Arrow's default memory pool, whose allocator libarrow chooses when it first uses the pool: the one that
    the Arrow build prefers (jemalloc, then mimalloc, then the system allocator, of those it was built with), or the
    one named by the \c ARROW_DEFAULT_MEMORY_POOL environment variable (\c "jemalloc", \c "mimalloc" or
    \c "system").

    It must be the default pool, as Arrow allocates from it in places where it is given no pool or ignores the pool
    it is given (arrow::ipc::SerializeSchema(), which the Parquet writer uses to store the Arrow schema, builds its
    message with IpcWriteOptions::Defaults(), for example); a module that gave Arrow another pool would allocate
    from two, which valgrind reports as an \c Invalid \c free() when one of them is mimalloc (issues #6171 and
    #6210).  Every option and builder that takes a pool is given this one, so that the module does not depend on
    Arrow's defaults.
*/
static arrow::MemoryPool* qoreArrowMemoryPool() {
    return arrow::default_memory_pool();
}

static bool checkParquetCancel(int64_t i, const char* action, ExceptionSink* xsink) {
    return i && !(i % 100) && qore_check_cancel(xsink, action);
}

static bool checkArrowColumnStatus(const arrow::Status& status, ExceptionSink* xsink,
        const char* action, const std::string& column_name) {
    if (status.ok()) {
        return false;
    }
    xsink->raiseException("DATAFRAME-IO-ERROR", "%s for column '%s': %s",
        action, column_name.c_str(), status.ToString().c_str());
    return true;
}

static std::shared_ptr<arrow::Buffer> wrapBinaryAsArrowBuffer(const BinaryNode* data,
        ExceptionSink* xsink) {
    assert(data);
    if (data->size() > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Arrow IPC input is too large: " QLLD " bytes exceeds the maximum supported size",
            static_cast<int64>(data->size()));
        return nullptr;
    }

    data->ref();
    std::shared_ptr<const BinaryNode> owner(data,
        [](const BinaryNode* owner) { const_cast<BinaryNode*>(owner)->deref(nullptr); });
    return std::shared_ptr<arrow::Buffer>(
        new arrow::Buffer(static_cast<const uint8_t*>(data->getPtr()), static_cast<int64_t>(data->size())),
        [owner = std::move(owner)](arrow::Buffer* buffer) {
            (void)owner;
            delete buffer;
        });
}

static size_t qoreDataFrameBitmapBytes(int64_t length, size_t bit_offset = 0) {
    return (bit_offset + static_cast<size_t>(length) + 7) / 8;
}

static bool qoreDataFrameBitmapGetBit(const uint8_t* bitmap, size_t bit) {
    return bitmap[bit / 8] & (uint8_t(1) << (bit % 8));
}

static void qoreDataFrameBitmapSetBit(std::vector<uint8_t>& bitmap, size_t bit) {
    bitmap[bit / 8] |= uint8_t(1) << (bit % 8);
}

static std::shared_ptr<arrow::Buffer> copyBitmapRangeToArrowBuffer(const uint8_t* source,
        size_t source_bit_offset, int64_t length, size_t target_bit_offset, ExceptionSink* xsink,
        const char* action) {
    if (!source || length <= 0) {
        return nullptr;
    }

    size_t byte_count = qoreDataFrameBitmapBytes(length, target_bit_offset);
    if (byte_count > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "DataFrame bitmap is too large for zero-copy Arrow export");
        return nullptr;
    }

    auto owner = std::make_shared<std::vector<uint8_t>>(byte_count, 0);
    for (int64_t i = 0; i < length; ++i) {
        if (checkParquetCancel(i, action, xsink)) {
            return nullptr;
        }
        if (qoreDataFrameBitmapGetBit(source, source_bit_offset + static_cast<size_t>(i))) {
            qoreDataFrameBitmapSetBit(*owner, target_bit_offset + static_cast<size_t>(i));
        }
    }

    return std::shared_ptr<arrow::Buffer>(new arrow::Buffer(owner->data(), static_cast<int64_t>(owner->size())),
        [owner = std::move(owner)](arrow::Buffer* buffer) {
            (void)owner;
            delete buffer;
        });
}

static std::shared_ptr<const QoreBufferNode> refQoreBufferOwner(const QoreBufferNode* buffer) {
    assert(buffer);
    buffer->ref();
    return std::shared_ptr<const QoreBufferNode>(buffer,
        [](const QoreBufferNode* owner) { const_cast<QoreBufferNode*>(owner)->deref(nullptr); });
}

static std::shared_ptr<arrow::Buffer> wrapQoreBufferMemory(const uint8_t* data, int64_t size,
        std::shared_ptr<const QoreBufferNode> owner) {
    if (!data || !size) {
        return nullptr;
    }
    return std::shared_ptr<arrow::Buffer>(new arrow::Buffer(data, size),
        [owner = std::move(owner)](arrow::Buffer* buffer) {
            (void)owner;
            delete buffer;
        });
}

struct QoreParquetReadOptions {
    struct Filter {
        //! the column name, in the default encoding, for the DataFrame filter
        std::string column;
        std::string op;
        QoreValue value;
        //! the column name in UTF-8, the encoding of Arrow names, for the Arrow and Parquet lookups (qore#6100)
        std::string arrow_column;
    };

    //! the column names in the default encoding, for the DataFrame projection
    std::vector<std::string> columns;
    //! the column names in UTF-8, the encoding of Arrow names, for the Arrow and Parquet lookups (qore#6100)
    std::vector<std::string> arrow_columns;
    std::vector<int> row_groups;
    std::vector<Filter> filters;
    int64_t batch_size = 0;
    bool has_columns = false;
    bool has_row_groups = false;
    bool has_filters = false;
    bool has_batch_size = false;
    bool has_use_threads = false;
    bool use_threads = false;
    bool use_statistics = true;
};

struct QoreParquetWriteOptions {
    int64_t row_group_size = 0;
    parquet::Compression::type compression = parquet::Compression::UNCOMPRESSED;
    bool has_row_group_size = false;
    bool has_compression = false;
    bool has_use_dictionary = false;
    bool use_dictionary = false;
    bool has_write_statistics = false;
    bool write_statistics = false;
    bool has_write_page_index = false;
    bool write_page_index = false;
    bool has_use_threads = false;
    bool use_threads = false;
    bool store_schema = false;
    bool sync = true;
};

static std::string qoreParquetLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(qore_tolower(c)); });
    return value;
}

static std::string qoreParquetStringValue(QoreValue value) {
    QoreStringValueHelper str(value);
    return dataFrameStdString(*str);
}

static bool qoreParquetReadStringListOption(const QoreHashNode* options, const char* key,
        std::vector<std::string>& out, bool& has_option, ExceptionSink* xsink) {
    QoreValue value = options->getKeyValue(key);
    if (value.isNullOrNothing()) {
        return true;
    }

    has_option = true;
    if (value.getType() == NT_STRING) {
        out.push_back(qoreParquetStringValue(value));
        return true;
    }
    if (value.getType() != NT_LIST) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option '%s' expects a string or list of strings, got %s",
            key, value.getFullTypeName());
        return false;
    }

    const QoreListNode* list = value.get<const QoreListNode>();
    for (size_t i = 0; i < list->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "parsing Parquet string option list")) {
            return false;
        }
        QoreValue entry = list->retrieveEntry(i);
        if (entry.isNullOrNothing() || entry.getType() != NT_STRING) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option '%s' entry " QLLD " expects a string, got %s",
                key, static_cast<int64>(i), entry.getFullTypeName());
            return false;
        }
        out.push_back(qoreParquetStringValue(entry));
    }
    return true;
}

static bool qoreParquetReadIntListOption(const QoreHashNode* options, const char* key,
        std::vector<int>& out, bool& has_option, ExceptionSink* xsink) {
    QoreValue value = options->getKeyValue(key);
    if (value.isNullOrNothing()) {
        return true;
    }

    has_option = true;
    if (value.getType() != NT_LIST) {
        int64_t v = value.getAsBigInt();
        if (v < 0 || v > std::numeric_limits<int>::max()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option '%s' row group " QLLD " is outside the supported range",
                key, (int64)v);
            return false;
        }
        out.push_back(static_cast<int>(v));
        return true;
    }

    const QoreListNode* list = value.get<const QoreListNode>();
    for (size_t i = 0; i < list->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "parsing Parquet row-group option list")) {
            return false;
        }
        QoreValue entry = list->retrieveEntry(i);
        int64_t v = entry.getAsBigInt();
        if (v < 0 || v > std::numeric_limits<int>::max()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option '%s' entry " QLLD " row group " QLLD " is outside the supported range",
                key, static_cast<int64>(i), (int64)v);
            return false;
        }
        out.push_back(static_cast<int>(v));
    }
    return true;
}

static bool qoreParquetFilterOperatorValid(const std::string& op) {
    return op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">="
        || op == "in" || op == "not_in"
        || op == "contains" || op == "startswith" || op == "endswith"
        || op == "is_null" || op == "not_null";
}

static bool qoreParquetFilterNeedsValue(const std::string& op) {
    return op != "is_null" && op != "not_null";
}

static bool qoreParquetReadFilterHash(const QoreHashNode* filter, int64_t index,
        QoreParquetReadOptions::Filter& out, ExceptionSink* xsink) {
    QoreValue column = filter->getKeyValue("column");
    if (column.getType() != NT_STRING) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " key 'column' expects a string, got %s",
            (int64)index, column.getFullTypeName());
        return false;
    }
    out.column = qoreParquetStringValue(column);
    if (out.column.empty()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " key 'column' must not be empty", (int64)index);
        return false;
    }
    // a column name is in the default encoding, and an Arrow name in UTF-8 (qore#6100)
    if (dataFrameUtf8Bytes(out.column.data(), out.column.size(), QCS_DEFAULT, out.arrow_column, xsink)) {
        return false;
    }

    QoreValue op = filter->getKeyValue("op");
    if (op.getType() != NT_STRING) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " key 'op' expects a string, got %s",
            (int64)index, op.getFullTypeName());
        return false;
    }
    out.op = qoreParquetStringValue(op);
    if (!qoreParquetFilterOperatorValid(out.op)) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " has unsupported operator '%s'; expected one of: "
            "==, !=, <, <=, >, >=, in, not_in, contains, startswith, endswith, is_null, not_null",
            (int64)index, out.op.c_str());
        return false;
    }

    bool value_exists = false;
    out.value = filter->getKeyValueExistence("value", value_exists);
    if (qoreParquetFilterNeedsValue(out.op) && !value_exists) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " operator '%s' requires key 'value'",
            (int64)index, out.op.c_str());
        return false;
    }
    if ((out.op == "in" || out.op == "not_in") && out.value.getType() != NT_LIST) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' entry " QLLD " operator '%s' expects key 'value' to be a list, got %s",
            (int64)index, out.op.c_str(), out.value.getFullTypeName());
        return false;
    }
    return true;
}

static bool qoreParquetReadFiltersOption(const QoreHashNode* options,
        std::vector<QoreParquetReadOptions::Filter>& out, bool& has_option, ExceptionSink* xsink) {
    QoreValue value = options->getKeyValue("filters");
    if (value.isNullOrNothing()) {
        return true;
    }

    if (value.getType() != NT_LIST) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "Parquet option 'filters' expects a list of filter hashes, got %s",
            value.getFullTypeName());
        return false;
    }

    const QoreListNode* list = value.get<const QoreListNode>();
    for (size_t i = 0; i < list->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "parsing Parquet filter option list")) {
            return false;
        }
        QoreValue entry = list->retrieveEntry(i);
        if (entry.getType() != NT_HASH) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option 'filters' entry " QLLD " expects a hash, got %s",
                static_cast<int64>(i), entry.getFullTypeName());
            return false;
        }
        QoreParquetReadOptions::Filter filter;
        if (!qoreParquetReadFilterHash(entry.get<const QoreHashNode>(), static_cast<int64_t>(i), filter, xsink)) {
            return false;
        }
        out.push_back(filter);
    }
    has_option = !out.empty();
    return true;
}

static bool qoreParquetReadOptions(const QoreHashNode* options, QoreParquetReadOptions& parsed,
        ExceptionSink* xsink) {
    if (!options) {
        return true;
    }
    if (!qoreParquetReadStringListOption(options, "columns", parsed.columns, parsed.has_columns, xsink)
            || !qoreParquetReadIntListOption(options, "row_groups", parsed.row_groups, parsed.has_row_groups, xsink)
            || !qoreParquetReadFiltersOption(options, parsed.filters, parsed.has_filters, xsink)) {
        return false;
    }
    // a column name is in the default encoding, and an Arrow name in UTF-8 (qore#6100)
    parsed.arrow_columns.resize(parsed.columns.size());
    for (size_t i = 0; i < parsed.columns.size(); ++i) {
        if (dataFrameUtf8Bytes(parsed.columns[i].data(), parsed.columns[i].size(), QCS_DEFAULT,
                parsed.arrow_columns[i], xsink)) {
            return false;
        }
    }

    QoreValue batch_size = options->getKeyValue("batch_size");
    if (!batch_size.isNullOrNothing()) {
        parsed.batch_size = batch_size.getAsBigInt();
        parsed.has_batch_size = true;
        if (parsed.batch_size <= 0) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option 'batch_size' must be greater than zero; got " QLLD,
                (int64)parsed.batch_size);
            return false;
        }
    }

    QoreValue use_threads = options->getKeyValue("use_threads");
    if (!use_threads.isNullOrNothing()) {
        parsed.use_threads = use_threads.getAsBool();
        parsed.has_use_threads = true;
    }

    QoreValue use_statistics = options->getKeyValue("use_statistics");
    if (!use_statistics.isNullOrNothing()) {
        parsed.use_statistics = use_statistics.getAsBool();
    }
    return true;
}

static bool qoreParquetCompressionFromName(const std::string& name,
        parquet::Compression::type& compression, const char** canonical_out = nullptr) {
    std::string lower = qoreParquetLower(name);
    const char* canonical = nullptr;
    if (lower == "none" || lower == "uncompressed") {
        compression = parquet::Compression::UNCOMPRESSED;
        canonical = "none";
    } else if (lower == "snappy") {
        compression = parquet::Compression::SNAPPY;
        canonical = "snappy";
    } else if (lower == "gzip" || lower == "gz") {
        compression = parquet::Compression::GZIP;
        canonical = "gzip";
    } else if (lower == "brotli" || lower == "br") {
        compression = parquet::Compression::BROTLI;
        canonical = "brotli";
    } else if (lower == "zstd") {
        compression = parquet::Compression::ZSTD;
        canonical = "zstd";
    } else if (lower == "lz4") {
        // Arrow writes parquet::Compression::LZ4 as the Parquet codec LZ4_RAW; Parquet has no codec for the LZ4
        // frame format (Arrow's LZ4_FRAME), and its codec LZ4 (Hadoop framing, Arrow's LZ4_HADOOP) is deprecated
        // but still read
        compression = parquet::Compression::LZ4;
        canonical = "lz4";
    } else if (lower == "lz4_raw" || lower == "lz4-raw") {
        compression = parquet::Compression::LZ4;
        canonical = "lz4_raw";
    } else {
        return false;
    }
    if (canonical_out) {
        *canonical_out = canonical;
    }
    return true;
}

#ifdef DEBUG
//! Debug hook: simulates a Parquet compression codec being unavailable in Arrow (-1 = none disabled; qore#8537)
static std::atomic<int> g_disabled_parquet_codec{-1};
#endif

//! Returns true if the linked Arrow library supports the given Parquet compression codec (qore#8537)
static bool qoreParquetCodecIsAvailable(parquet::Compression::type compression) {
    if (compression == parquet::Compression::UNCOMPRESSED) {
        return true;
    }
#ifdef DEBUG
    if (static_cast<int>(compression) == g_disabled_parquet_codec.load(std::memory_order_acquire)) {
        return false;
    }
#endif
    return arrow::util::Codec::IsAvailable(compression);
}

static bool qoreParquetWriteOptions(const QoreHashNode* options, QoreParquetWriteOptions& parsed,
        ExceptionSink* xsink) {
    if (!options) {
        return true;
    }

    QoreValue row_group_size = options->getKeyValue("row_group_size");
    if (!row_group_size.isNullOrNothing()) {
        parsed.row_group_size = row_group_size.getAsBigInt();
        parsed.has_row_group_size = true;
        if (parsed.row_group_size <= 0) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet option 'row_group_size' must be greater than zero; got " QLLD,
                (int64)parsed.row_group_size);
            return false;
        }
    }

    QoreValue compression = options->getKeyValue("compression");
    if (!compression.isNullOrNothing()) {
        std::string codec = qoreParquetStringValue(compression);
        parsed.has_compression = true;
        const char* canonical = nullptr;
        if (!qoreParquetCompressionFromName(codec, parsed.compression, &canonical)) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "unsupported Parquet compression '%s'; expected one of: none, snappy, gzip, brotli, zstd, lz4, lz4_raw",
                codec.c_str());
            return false;
        }
        if (!qoreParquetCodecIsAvailable(parsed.compression)) {
            if (codec != canonical) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "Parquet compression codec '%s' (%s) is not available in the linked Apache Arrow library",
                    codec.c_str(), canonical);
            } else {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "Parquet compression codec '%s' is not available in the linked Apache Arrow library",
                    codec.c_str());
            }
            return false;
        }
    }

    QoreValue use_dictionary = options->getKeyValue("use_dictionary");
    if (!use_dictionary.isNullOrNothing()) {
        parsed.use_dictionary = use_dictionary.getAsBool();
        parsed.has_use_dictionary = true;
    }

    QoreValue write_statistics = options->getKeyValue("write_statistics");
    if (!write_statistics.isNullOrNothing()) {
        parsed.write_statistics = write_statistics.getAsBool();
        parsed.has_write_statistics = true;
    }

    QoreValue write_page_index = options->getKeyValue("write_page_index");
    if (!write_page_index.isNullOrNothing()) {
        parsed.write_page_index = write_page_index.getAsBool();
        parsed.has_write_page_index = true;
    }

    QoreValue use_threads = options->getKeyValue("use_threads");
    if (!use_threads.isNullOrNothing()) {
        parsed.use_threads = use_threads.getAsBool();
        parsed.has_use_threads = true;
    }

    QoreValue store_schema = options->getKeyValue("store_schema");
    if (!store_schema.isNullOrNothing()) {
        parsed.store_schema = store_schema.getAsBool();
    }

    QoreValue sync = options->getKeyValue("sync");
    if (!sync.isNullOrNothing()) {
        parsed.sync = sync.getAsBool();
    }
    return true;
}

static std::string qoreParquetTopLevelName(const std::string& path) {
    size_t dot = path.find('.');
    return dot == std::string::npos ? path : path.substr(0, dot);
}

static std::vector<int> qoreParquetColumnIndicesForNames(
        const std::unique_ptr<parquet::arrow::FileReader>& reader,
        const std::vector<std::string>& names, ExceptionSink* xsink) {
    std::vector<int> indices;
    std::set<std::string> available;
    const parquet::SchemaDescriptor* schema = reader->parquet_reader()->metadata()->schema();

    for (int i = 0; i < schema->num_columns(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "collecting Parquet column names")) {
            return {};
        }
        const parquet::ColumnDescriptor* column = schema->Column(i);
        available.insert(qoreParquetTopLevelName(column->path()->ToDotString()));
    }

    for (size_t n = 0; n < names.size(); ++n) {
        if (n && !(n % 100) && qore_check_cancel(xsink, "resolving Parquet projected columns")) {
            return {};
        }
        const std::string& name = names[n];
        bool found = false;
        for (int i = 0; i < schema->num_columns(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "matching Parquet projected columns")) {
                return {};
            }
            const parquet::ColumnDescriptor* column = schema->Column(i);
            if (qoreParquetTopLevelName(column->path()->ToDotString()) == name) {
                found = true;
                if (std::find(indices.begin(), indices.end(), i) == indices.end()) {
                    indices.push_back(i);
                }
            }
        }
        if (!found) {
            std::ostringstream available_names;
            size_t i = 0;
            for (const auto& value : available) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "formatting Parquet column names")) {
                    return {};
                }
                if (i++) {
                    available_names << ", ";
                }
                available_names << value;
            }
            // the names are in UTF-8, the encoding of Arrow names (qore#6100)
            QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
            desc->sprintf("Parquet file has no top-level column '%s'; available columns: %s", name.c_str(),
                available_names.str().c_str());
            xsink->raiseException("DATAFRAME-IO-ERROR", desc);
            return {};
        }
    }
    return indices;
}

static void qoreParquetAppendFilterColumns(std::vector<std::string>& names,
        const std::vector<QoreParquetReadOptions::Filter>& filters, ExceptionSink* xsink) {
    for (size_t i = 0; i < filters.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "adding Parquet filter columns")) {
            return;
        }
        const std::string& name = filters[i].arrow_column;
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
}

static QoreListNode* qoreParquetBuildColumnList(const std::vector<std::string>& names,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> list(new QoreListNode(stringTypeInfo), xsink);
    for (size_t i = 0; i < names.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building Parquet projection list")) {
            return nullptr;
        }
        list->push(new QoreStringNode(names[i]), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return list.release();
}

static int qoreParquetUniqueLeafIndexForTopLevelName(
        const std::unique_ptr<parquet::arrow::FileReader>& reader, const std::string& name,
        ExceptionSink* xsink) {
    const parquet::SchemaDescriptor* schema = reader->parquet_reader()->metadata()->schema();
    int found = -1;
    for (int i = 0; i < schema->num_columns(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "resolving Parquet filter column statistics")) {
            return -1;
        }
        const parquet::ColumnDescriptor* column = schema->Column(i);
        if (qoreParquetTopLevelName(column->path()->ToDotString()) != name) {
            continue;
        }
        if (found >= 0) {
            return -1;
        }
        found = i;
    }
    return found;
}

static int qoreParquetCompareStringBytes(const std::string& lhs, const std::string& rhs) {
    int result = lhs.compare(rhs);
    return result < 0 ? -1 : result > 0 ? 1 : 0;
}

template <typename L, typename R>
static int qoreParquetCompareScalar(const L& lhs, const R& rhs) {
    return lhs < rhs ? -1 : rhs < lhs ? 1 : 0;
}

static bool qoreParquetRangeMayMatch(int min_cmp, int max_cmp, const std::string& op) {
    if (op == "==") {
        return min_cmp <= 0 && max_cmp >= 0;
    }
    if (op == "!=") {
        return !(min_cmp == 0 && max_cmp == 0);
    }
    if (op == "<") {
        return min_cmp < 0;
    }
    if (op == "<=") {
        return min_cmp <= 0;
    }
    if (op == ">") {
        return max_cmp > 0;
    }
    if (op == ">=") {
        return max_cmp >= 0;
    }
    return true;
}

static bool qoreParquetStatsMinMaxExact(const std::shared_ptr<parquet::Statistics>& stats) {
#if PARQUET_VERSION_MAJOR >= 23
    std::optional<bool> min_exact = stats->is_min_value_exact();
    std::optional<bool> max_exact = stats->is_max_value_exact();
    return !(min_exact && !*min_exact) && !(max_exact && !*max_exact);
#else
    return false;
#endif
}

template <typename DType, typename T>
static bool qoreParquetTypedStatsMayMatch(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter, const T& value) {
    if (!stats || !stats->HasMinMax()) {
        return true;
    }
    auto typed = std::static_pointer_cast<parquet::TypedStatistics<DType>>(stats);
    return qoreParquetRangeMayMatch(
        qoreParquetCompareScalar(typed->min(), value),
        qoreParquetCompareScalar(typed->max(), value),
        filter.op);
}

static bool qoreParquetStringStatsMayMatch(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter, const std::string& value) {
    if (!stats || !stats->HasMinMax()) {
        return true;
    }
    if (!qoreParquetStatsMinMaxExact(stats)) {
        return true;
    }
    auto typed = std::static_pointer_cast<parquet::ByteArrayStatistics>(stats);
    std::string min = parquet::ByteArrayToString(typed->min());
    return qoreParquetRangeMayMatch(
        qoreParquetCompareStringBytes(min, value),
        qoreParquetCompareStringBytes(parquet::ByteArrayToString(typed->max()), value),
        filter.op);
}

static bool qoreParquetDateFilterToMicros(QoreValue value, int64_t& micros) {
    if (value.getType() != NT_DATE) {
        return false;
    }
    const DateTimeNode* dt = value.get<const DateTimeNode>();
    if (dt->isRelative()) {
        return false;
    }
    micros = dt->getEpochMicrosecondsUTC();
    return true;
}

static bool qoreParquetMicrosToLogicalTimeUnit(int64_t micros,
        parquet::LogicalType::TimeUnit::unit unit, int64_t& value) {
    switch (unit) {
        case parquet::LogicalType::TimeUnit::MILLIS:
            if (micros % 1000) {
                return false;
            }
            value = micros / 1000;
            return true;
        case parquet::LogicalType::TimeUnit::MICROS:
            value = micros;
            return true;
        case parquet::LogicalType::TimeUnit::NANOS:
            if (micros > std::numeric_limits<int64_t>::max() / 1000
                    || micros < std::numeric_limits<int64_t>::min() / 1000) {
                return false;
            }
            value = micros * 1000;
            return true;
        default:
            return false;
    }
}

static bool qoreParquetStatsMayMatchTimestamp(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter,
        const std::shared_ptr<const parquet::LogicalType>& logical_type) {
    if (filter.op == "contains" || filter.op == "startswith" || filter.op == "endswith") {
        return true;
    }

    int64_t micros = 0;
    if (!qoreParquetDateFilterToMicros(filter.value, micros)) {
        return true;
    }

    auto ts_type = std::static_pointer_cast<const parquet::TimestampLogicalType>(logical_type);
    int64_t value = 0;
    if (!qoreParquetMicrosToLogicalTimeUnit(micros, ts_type->time_unit(), value)) {
        return true;
    }
    return qoreParquetTypedStatsMayMatch<parquet::Int64Type>(stats, filter, value);
}

static bool qoreParquetStatsMayMatchDate32(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter) {
    if (filter.op == "contains" || filter.op == "startswith" || filter.op == "endswith") {
        return true;
    }

    int64_t micros = 0;
    if (!qoreParquetDateFilterToMicros(filter.value, micros)) {
        return true;
    }

    constexpr int64_t micros_per_day = 86400LL * 1000000LL;
    if (micros % micros_per_day) {
        return true;
    }
    int64_t days = micros / micros_per_day;
    if (days < std::numeric_limits<int32_t>::min() || days > std::numeric_limits<int32_t>::max()) {
        return true;
    }
    return qoreParquetTypedStatsMayMatch<parquet::Int32Type>(stats, filter, static_cast<int32_t>(days));
}

//! sets the decimal string of a value for a decimal128 column with the given precision and scale
/** A number is converted with its exact decimal value when it has one that fits the column, and otherwise with its
    display string (QoreNumberNode::getDecimalString(); issue #6837)

    @return 0 for no error, -1 for an error (raised in \a xsink)
*/
static int qoreDecimalValueString(QoreValue value, int32_t precision, int32_t scale, std::string& out,
        ExceptionSink* xsink) {
    if (value.getType() == NT_NUMBER) {
        QoreString str;
        if (value.get<const QoreNumberNode>()->getDecimalString(str, precision, scale, xsink)) {
            return -1;
        }
        out = dataFrameStdString(&str);
        return 0;
    }
    QoreStringValueHelper str(value);
    out = dataFrameStdString(*str);
    return 0;
}

static bool qoreParquetDecimalFilterValue(QoreValue value, int32_t column_precision, int32_t scale,
        arrow::Decimal128& out) {
    std::string str;
    {
        ExceptionSink xsink;
        if (qoreDecimalValueString(value, column_precision, scale, str, &xsink)) {
            xsink.clear();
            return false;
        }
    }
    arrow::Decimal128 dec_val;
    int32_t precision = 0;
    int32_t value_scale = 0;
    // the whole string is parsed, so a value with a NUL character is not a decimal number
    auto status = arrow::Decimal128::FromString(str, &dec_val, &precision, &value_scale);
    if (!status.ok()) {
        return false;
    }
    if (value_scale == scale) {
        out = dec_val;
        return true;
    }
    auto rescaled = dec_val.Rescale(value_scale, scale);
    if (!rescaled.ok()) {
        return false;
    }
    out = rescaled.ValueOrDie();
    return true;
}

static bool qoreParquetDecimalRangeMayMatch(const arrow::Decimal128& min,
        const arrow::Decimal128& max, const QoreParquetReadOptions::Filter& filter,
        const arrow::Decimal128& value) {
    return qoreParquetRangeMayMatch(
        qoreParquetCompareScalar(min, value),
        qoreParquetCompareScalar(max, value),
        filter.op);
}

template <typename DType>
static bool qoreParquetIntDecimalStatsMayMatch(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter, const arrow::Decimal128& value) {
    if (!stats || !stats->HasMinMax() || !qoreParquetStatsMinMaxExact(stats)) {
        return true;
    }

    auto typed = std::static_pointer_cast<parquet::TypedStatistics<DType>>(stats);
    return qoreParquetDecimalRangeMayMatch(
        arrow::Decimal128(static_cast<int64_t>(typed->min())),
        arrow::Decimal128(static_cast<int64_t>(typed->max())),
        filter, value);
}

static bool qoreParquetByteArrayDecimalStatsMayMatch(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter, const arrow::Decimal128& value) {
    if (!stats || !stats->HasMinMax() || !qoreParquetStatsMinMaxExact(stats)) {
        return true;
    }

    auto typed = std::static_pointer_cast<parquet::ByteArrayStatistics>(stats);
    auto min = arrow::Decimal128::FromBigEndian(typed->min().ptr, typed->min().len);
    auto max = arrow::Decimal128::FromBigEndian(typed->max().ptr, typed->max().len);
    if (!min.ok() || !max.ok()) {
        return true;
    }
    return qoreParquetDecimalRangeMayMatch(min.ValueOrDie(), max.ValueOrDie(), filter, value);
}

static bool qoreParquetFixedLenDecimalStatsMayMatch(const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter, const arrow::Decimal128& value, int32_t length) {
    if (!stats || !stats->HasMinMax() || !qoreParquetStatsMinMaxExact(stats)
            || length <= 0 || length > 16) {
        return true;
    }

    auto typed = std::static_pointer_cast<parquet::FLBAStatistics>(stats);
    auto min = arrow::Decimal128::FromBigEndian(typed->min().ptr, length);
    auto max = arrow::Decimal128::FromBigEndian(typed->max().ptr, length);
    if (!min.ok() || !max.ok()) {
        return true;
    }
    return qoreParquetDecimalRangeMayMatch(min.ValueOrDie(), max.ValueOrDie(), filter, value);
}

static bool qoreParquetStatsMayMatchDecimal(const parquet::ColumnDescriptor* column,
        const std::shared_ptr<parquet::Statistics>& stats,
        const QoreParquetReadOptions::Filter& filter,
        const std::shared_ptr<const parquet::LogicalType>& logical_type) {
    if (filter.op == "contains" || filter.op == "startswith" || filter.op == "endswith") {
        return true;
    }

    auto dec_type = std::static_pointer_cast<const parquet::DecimalLogicalType>(logical_type);
    arrow::Decimal128 value;
    if (!qoreParquetDecimalFilterValue(filter.value, dec_type->precision(), dec_type->scale(), value)) {
        return true;
    }

    switch (column->physical_type()) {
        case parquet::Type::INT32:
            return qoreParquetIntDecimalStatsMayMatch<parquet::Int32Type>(stats, filter, value);
        case parquet::Type::INT64:
            return qoreParquetIntDecimalStatsMayMatch<parquet::Int64Type>(stats, filter, value);
        case parquet::Type::BYTE_ARRAY:
            return qoreParquetByteArrayDecimalStatsMayMatch(stats, filter, value);
        case parquet::Type::FIXED_LEN_BYTE_ARRAY:
            return qoreParquetFixedLenDecimalStatsMayMatch(stats, filter, value, column->type_length());
        default:
            return true;
    }
}

//! returns true if the statistics of a column can exclude rows for a filter comparison with the given value
/** A row group is skipped only if no cell of it can match the filter, which DataFrame::filter() evaluates on the
    rows read as the core comparison operators compare the cell that the DataFrame gets and the value (qore#6061); so
    the statistics are used only where they order the column's values as the core operators do for the value, which
    is for the values with which DataFrame::filter() uses the typed comparison of the column: a value of the column's
    own type (an absolute date for a date or timestamp column, a string for a string column, whose cells are in
    UTF-8) and an int for a float column, and an int, which the core operators compare exactly, for a
    decimal column

    A timestamp column in nanoseconds is not pruned, as its cells are truncated to microseconds when they are read,
    and a decimal column is pruned only with an int that it can hold, which its scale can be applied to exactly
*/
static bool qoreParquetStatsCanPrune(const arrow::DataType& type, QoreValue value) {
    qore_type_t vt = value.getType();
    switch (type.id()) {
        case arrow::Type::BOOL:
            return vt == NT_BOOLEAN;
        // the statistics of a UINT32 or UINT64 column are ordered as unsigned values, but read as signed ones
        case arrow::Type::INT8:
        case arrow::Type::INT16:
        case arrow::Type::INT32:
        case arrow::Type::INT64:
        case arrow::Type::UINT8:
        case arrow::Type::UINT16:
            return vt == NT_INT;
        case arrow::Type::FLOAT:
        case arrow::Type::DOUBLE:
            return vt == NT_FLOAT || vt == NT_INT;
        case arrow::Type::STRING:
        case arrow::Type::LARGE_STRING:
            return vt == NT_STRING;
        case arrow::Type::DATE32:
        case arrow::Type::TIMESTAMP: {
            if (vt != NT_DATE) {
                return false;
            }
            if (type.id() == arrow::Type::TIMESTAMP
                    && static_cast<const arrow::TimestampType&>(type).unit() == arrow::TimeUnit::NANO) {
                return false;
            }
            const DateTimeNode* dt = value.get<const DateTimeNode>();
            if (dt->isRelative()) {
                return false;
            }
            // the epoch microseconds of the date must fit in an int64
            constexpr int64 max_seconds = std::numeric_limits<int64_t>::max() / 1000000 - 1;
            int64 seconds = dt->getEpochSecondsUTC();
            return seconds <= max_seconds && seconds >= -max_seconds;
        }
        case arrow::Type::DECIMAL128:
        case arrow::Type::DECIMAL256: {
            if (vt != NT_INT) {
                return false;
            }
            // the int must have no more digits than the integer part of the column, or the rescaled value can
            // overflow
            const arrow::DecimalType& dec_type = static_cast<const arrow::DecimalType&>(type);
            int int_digits = dec_type.precision() - dec_type.scale();
            uint64_t magnitude = value.getAsBigInt() < 0
                ? 0 - static_cast<uint64_t>(value.getAsBigInt())
                : static_cast<uint64_t>(value.getAsBigInt());
            int digits = 0;
            while (magnitude) {
                ++digits;
                magnitude /= 10;
            }
            // a Decimal128 holds 38 digits
            return digits <= int_digits && digits + dec_type.scale() <= 38;
        }
        default:
            return false;
    }
}

static bool qoreParquetStatsMayMatch(const parquet::ColumnDescriptor* column, const arrow::DataType& type,
        const std::shared_ptr<parquet::Statistics>& stats,
        int64_t row_count, const QoreParquetReadOptions::Filter& orig_filter,
        ExceptionSink* xsink = nullptr) {
    // the core operators compare an enum member as its value
    const QoreParquetReadOptions::Filter filter{orig_filter.column, orig_filter.op,
        orig_filter.value.isEnum() ? orig_filter.value.getEnumMember()->getValue() : orig_filter.value,
        orig_filter.arrow_column};
    bool cmp_is_null = filter.value.isNullOrNothing();
    bool has_null_count = stats && stats->HasNullCount();
    int64_t null_count = has_null_count ? stats->null_count() : 0;

    if (filter.op == "is_null" || (filter.op == "==" && cmp_is_null)) {
        return !(has_null_count && null_count == 0);
    }
    if (filter.op == "not_null" || (filter.op == "!=" && cmp_is_null)) {
        return !(has_null_count && null_count == row_count);
    }
    if (cmp_is_null) {
        return true;
    }
    if (filter.op == "in") {
        if (filter.value.getType() != NT_LIST) {
            return true;
        }
        const QoreListNode* values = filter.value.get<const QoreListNode>();
        for (size_t i = 0; i < values->size(); ++i) {
            if (i && !(i % 100) && xsink
                    && qore_check_cancel(xsink, "checking Parquet list filter statistics")) {
                return true;
            }
            QoreParquetReadOptions::Filter eq_filter{filter.column, "==", values->retrieveEntry(i),
                filter.arrow_column};
            if (qoreParquetStatsMayMatch(column, type, stats, row_count, eq_filter, xsink)) {
                return true;
            }
        }
        return false;
    }
    if (filter.op == "not_in") {
        return true;
    }
    if (has_null_count && null_count == row_count) {
        return false;
    }
    if (!stats || !stats->HasMinMax()) {
        return true;
    }
    if (!qoreParquetStatsCanPrune(type, filter.value)) {
        return true;
    }

    auto logical_type = column->logical_type();
    if (logical_type) {
        switch (logical_type->type()) {
            case parquet::LogicalType::Type::TIMESTAMP:
                if (column->physical_type() == parquet::Type::INT64) {
                    return qoreParquetStatsMayMatchTimestamp(stats, filter, logical_type);
                }
                break;
            case parquet::LogicalType::Type::DATE:
                if (column->physical_type() == parquet::Type::INT32) {
                    return qoreParquetStatsMayMatchDate32(stats, filter);
                }
                break;
            case parquet::LogicalType::Type::DECIMAL:
                return qoreParquetStatsMayMatchDecimal(column, stats, filter, logical_type);
            default:
                break;
        }
    }

    switch (column->physical_type()) {
        case parquet::Type::BOOLEAN:
            if (filter.op != "==" && filter.op != "!=") {
                return true;
            }
            return qoreParquetTypedStatsMayMatch<parquet::BooleanType>(stats, filter, filter.value.getAsBool());
        case parquet::Type::INT32: {
            int64_t value = filter.value.getAsBigInt();
            if (value < std::numeric_limits<int32_t>::min()) {
                return filter.op == "!=" || filter.op == ">" || filter.op == ">=";
            }
            if (value > std::numeric_limits<int32_t>::max()) {
                return filter.op == "!=" || filter.op == "<" || filter.op == "<=";
            }
            return qoreParquetTypedStatsMayMatch<parquet::Int32Type>(stats, filter,
                static_cast<int32_t>(value));
        }
        case parquet::Type::INT64:
            return qoreParquetTypedStatsMayMatch<parquet::Int64Type>(stats, filter, filter.value.getAsBigInt());
        case parquet::Type::FLOAT: {
            // a NaN cell, which the statistics leave out, matches != with any value
            double value = filter.value.getAsFloat();
            if (std::isnan(value) || filter.op == "!=") {
                return true;
            }
            // the cells are compared with the value as doubles, so the value is not rounded to a float
            return qoreParquetTypedStatsMayMatch<parquet::FloatType>(stats, filter, value);
        }
        case parquet::Type::DOUBLE: {
            double value = filter.value.getAsFloat();
            if (std::isnan(value) || filter.op == "!=") {
                return true;
            }
            return qoreParquetTypedStatsMayMatch<parquet::DoubleType>(stats, filter, value);
        }
        case parquet::Type::BYTE_ARRAY: {
            if (filter.op == "contains" || filter.op == "startswith" || filter.op == "endswith") {
                return true;
            }
            // the core operators convert the value to the encoding of the cells, which is UTF-8 here
            ExceptionSink conv_xsink;
            QoreStringValueHelper str(filter.value, QCS_UTF8, &conv_xsink);
            if (conv_xsink) {
                conv_xsink.clear();
                return true;
            }
            return qoreParquetStringStatsMayMatch(stats, filter, dataFrameStdString(*str));
        }
        default:
            return true;
    }
}

static bool qoreParquetRowGroupMayMatch(const std::unique_ptr<parquet::arrow::FileReader>& reader,
        const arrow::Schema& schema, int row_group, const QoreParquetReadOptions::Filter& filter,
        ExceptionSink* xsink) {
    int column_index = qoreParquetUniqueLeafIndexForTopLevelName(reader, filter.arrow_column, xsink);
    if (*xsink || column_index < 0) {
        return true;
    }

    // the Arrow type of the column gives the type of the DataFrame column that the rows are read into
    std::shared_ptr<arrow::Field> field = schema.GetFieldByName(filter.arrow_column);
    if (!field) {
        return true;
    }

    auto metadata = reader->parquet_reader()->metadata();
    std::unique_ptr<parquet::RowGroupMetaData> rg = metadata->RowGroup(row_group);
    std::unique_ptr<parquet::ColumnChunkMetaData> chunk = rg->ColumnChunk(column_index);
    return qoreParquetStatsMayMatch(metadata->schema()->Column(column_index), *field->type(), chunk->statistics(),
        rg->num_rows(), filter, xsink);
}

static std::vector<int> qoreParquetInitialRowGroups(
        const std::unique_ptr<parquet::arrow::FileReader>& reader,
        const QoreParquetReadOptions& options, ExceptionSink* xsink) {
    if (options.has_row_groups) {
        return options.row_groups;
    }

    std::vector<int> row_groups;
    row_groups.reserve(reader->num_row_groups());
    for (int i = 0; i < reader->num_row_groups(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building Parquet row-group list")) {
            return {};
        }
        row_groups.push_back(i);
    }
    return row_groups;
}

static std::vector<int> qoreParquetFilteredRowGroups(
        const std::unique_ptr<parquet::arrow::FileReader>& reader,
        const QoreParquetReadOptions& options, ExceptionSink* xsink) {
    std::vector<int> row_groups = qoreParquetInitialRowGroups(reader, options, xsink);
    if (*xsink) {
        return {};
    }
    if (!options.has_filters || !options.use_statistics) {
        return row_groups;
    }
    std::shared_ptr<arrow::Schema> schema;
    if (!reader->GetSchema(&schema).ok() || !schema) {
        return row_groups;
    }

    std::vector<int> selected;
    selected.reserve(row_groups.size());
    for (size_t r = 0; r < row_groups.size(); ++r) {
        if (r && !(r % 100) && qore_check_cancel(xsink, "pruning Parquet row groups with statistics")) {
            return {};
        }
        bool may_match = true;
        for (size_t f = 0; f < options.filters.size(); ++f) {
            if (f && !(f % 100) && qore_check_cancel(xsink, "checking Parquet row-group filter statistics")) {
                return {};
            }
            if (!qoreParquetRowGroupMayMatch(reader, *schema, row_groups[r], options.filters[f], xsink)) {
                may_match = false;
                break;
            }
            if (*xsink) {
                return {};
            }
        }
        if (may_match) {
            selected.push_back(row_groups[r]);
        }
    }
    return selected;
}

static std::shared_ptr<arrow::Table> qoreParquetReorderTopLevelColumns(
        const std::shared_ptr<arrow::Table>& table, const std::vector<std::string>& names,
        ExceptionSink* xsink) {
    if (names.empty()) {
        return table;
    }

    std::vector<int> indices;
    indices.reserve(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "ordering Parquet projected columns")) {
            return nullptr;
        }
        int index = table->schema()->GetFieldIndex(names[i]);
        if (index < 0) {
            // the name is in UTF-8, the encoding of Arrow names (qore#6100)
            QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
            desc->sprintf("Parquet projection did not produce top-level column '%s'", names[i].c_str());
            xsink->raiseException("DATAFRAME-IO-ERROR", desc);
            return nullptr;
        }
        if (std::find(indices.begin(), indices.end(), index) == indices.end()) {
            indices.push_back(index);
        }
    }

    auto projected = table->SelectColumns(indices);
    if (!projected.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error ordering Parquet projected columns: %s",
            projected.status().ToString().c_str());
        return nullptr;
    }
    return projected.ValueOrDie();
}

static QoreBufferElementType arrowTypeToBufferElementType(const std::shared_ptr<arrow::DataType>& type) {
    switch (type->id()) {
        case arrow::Type::INT8:
            return QoreBufferElementType::Int8;
        case arrow::Type::INT16:
            return QoreBufferElementType::Int16;
        case arrow::Type::INT32:
            return QoreBufferElementType::Int32;
        case arrow::Type::INT64:
            return QoreBufferElementType::Int64;
        case arrow::Type::FLOAT:
            return QoreBufferElementType::Float32;
        case arrow::Type::DOUBLE:
            return QoreBufferElementType::Float64;
        case arrow::Type::BOOL:
            return QoreBufferElementType::Bool;
        case arrow::Type::DECIMAL128:
            return QoreBufferElementType::Decimal128;
        default:
            return QoreBufferElementType::Invalid;
    }
}

static bool arrowTypeUsesMicrosecondInt64Buffer(const std::shared_ptr<arrow::DataType>& type) {
    switch (type->id()) {
        case arrow::Type::TIMESTAMP:
            return std::static_pointer_cast<arrow::TimestampType>(type)->unit() == arrow::TimeUnit::MICRO;
        case arrow::Type::DURATION:
            return std::static_pointer_cast<arrow::DurationType>(type)->unit() == arrow::TimeUnit::MICRO;
        default:
            return false;
    }
}

static QoreBufferElementType arrowTypeToDenseBufferElementType(const std::shared_ptr<arrow::DataType>& type) {
    if (arrowTypeUsesMicrosecondInt64Buffer(type)) {
        return QoreBufferElementType::Int64;
    }
    return arrowTypeToBufferElementType(type);
}

static std::string arrowTimeUnitName(arrow::TimeUnit::type unit) {
    switch (unit) {
        case arrow::TimeUnit::SECOND:
            return "s";
        case arrow::TimeUnit::MILLI:
            return "ms";
        case arrow::TimeUnit::MICRO:
            return "us";
        case arrow::TimeUnit::NANO:
            return "ns";
    }
    return "us";
}

static arrow::TimeUnit::type arrowTimeUnitFromName(const std::string& unit) {
    if (unit == "s" || unit == "second") {
        return arrow::TimeUnit::SECOND;
    }
    if (unit == "ms" || unit == "milli") {
        return arrow::TimeUnit::MILLI;
    }
    if (unit == "ns" || unit == "nano") {
        return arrow::TimeUnit::NANO;
    }
    return arrow::TimeUnit::MICRO;
}

static std::shared_ptr<arrow::DataType> bufferElementTypeToArrowType(QoreBufferElementType type) {
    switch (type) {
        case QoreBufferElementType::Int8:
            return arrow::int8();
        case QoreBufferElementType::Int16:
            return arrow::int16();
        case QoreBufferElementType::Int32:
            return arrow::int32();
        case QoreBufferElementType::Int64:
            return arrow::int64();
        case QoreBufferElementType::Float32:
            return arrow::float32();
        case QoreBufferElementType::Float64:
            return arrow::float64();
        case QoreBufferElementType::Bool:
            return arrow::boolean();
        case QoreBufferElementType::String:
            return arrow::utf8();
        case QoreBufferElementType::Invalid:
        default:
            return nullptr;
    }
}

//! returns a column or field name, which is in the default encoding, in UTF-8, the encoding of Arrow names (qore#6100)
static std::string arrowName(const std::string& name, ExceptionSink* xsink) {
    std::string rv;
    dataFrameUtf8Bytes(name.data(), name.size(), QCS_DEFAULT, rv, xsink);
    return rv;
}

//! returns an Arrow name, which is in UTF-8, in the default encoding, the encoding of column names and hash keys
//! (qore#6100)
static std::string qoreName(const std::string& name, ExceptionSink* xsink) {
    std::string rv;
    dataFrameDefaultString(name, rv, xsink);
    return rv;
}

//! returns an Arrow name in the default encoding with no copy when the default encoding is UTF-8, for the struct
//! field names of each value (qore#6100)
/** @param buf the string that holds the name when it is converted

    @return the name in the default encoding (\a name or \a buf), or an empty string if a DATAFRAME-ENCODING-ERROR
    exception was raised
*/
static const std::string& qoreNameRef(const std::string& name, std::string& buf, ExceptionSink* xsink) {
    if (QCS_DEFAULT == QCS_UTF8) {
        return name;
    }
    if (dataFrameConvertFromUtf8(name, QCS_DEFAULT, buf, xsink)) {
        buf.clear();
    }
    return buf;
}

static QoreColumnarTypeDescriptor arrowTypeToColumnarDescriptor(const std::string& name,
        const std::shared_ptr<arrow::DataType>& type, bool nullable, ExceptionSink* xsink) {
    QoreColumnarTypeDescriptor desc;
    desc.name = name;
    desc.nullable = nullable;
    desc.native_type = type->ToString();
    desc.buffer_type = arrowTypeToDenseBufferElementType(type);

    switch (type->id()) {
        case arrow::Type::BOOL:
            desc.kind = QoreColumnarTypeKind::Bool;
            desc.column_type = QoreColumnarColumnType::Bool;
            break;
        case arrow::Type::INT8:
        case arrow::Type::INT16:
        case arrow::Type::INT32:
        case arrow::Type::INT64:
        case arrow::Type::UINT8:
        case arrow::Type::UINT16:
        case arrow::Type::UINT32:
        case arrow::Type::UINT64:
            desc.kind = QoreColumnarTypeKind::Int;
            desc.column_type = QoreColumnarColumnType::Int;
            break;
        case arrow::Type::HALF_FLOAT:
        case arrow::Type::FLOAT:
        case arrow::Type::DOUBLE:
            desc.kind = QoreColumnarTypeKind::Float;
            desc.column_type = QoreColumnarColumnType::Float;
            break;
        case arrow::Type::STRING:
        case arrow::Type::LARGE_STRING:
            desc.kind = QoreColumnarTypeKind::String;
            desc.column_type = QoreColumnarColumnType::String;
            break;
        case arrow::Type::BINARY:
        case arrow::Type::LARGE_BINARY:
        case arrow::Type::FIXED_SIZE_BINARY:
            desc.kind = QoreColumnarTypeKind::Binary;
            desc.column_type = QoreColumnarColumnType::Binary;
            if (type->id() == arrow::Type::FIXED_SIZE_BINARY) {
                desc.fixed_size = std::static_pointer_cast<arrow::FixedSizeBinaryType>(type)->byte_width();
            }
            break;
        case arrow::Type::DATE32:
        case arrow::Type::DATE64:
            desc.kind = QoreColumnarTypeKind::Date;
            desc.column_type = QoreColumnarColumnType::Date;
            break;
        case arrow::Type::TIMESTAMP: {
            auto ts_type = std::static_pointer_cast<arrow::TimestampType>(type);
            desc.kind = QoreColumnarTypeKind::Timestamp;
            desc.column_type = QoreColumnarColumnType::Date;
            desc.time_unit = arrowTimeUnitName(ts_type->unit());
            desc.timezone = ts_type->timezone();
            break;
        }
        case arrow::Type::TIME32:
            desc.kind = QoreColumnarTypeKind::Date;
            desc.column_type = QoreColumnarColumnType::Date;
            desc.time_unit = arrowTimeUnitName(std::static_pointer_cast<arrow::Time32Type>(type)->unit());
            break;
        case arrow::Type::TIME64:
            desc.kind = QoreColumnarTypeKind::Date;
            desc.column_type = QoreColumnarColumnType::Date;
            desc.time_unit = arrowTimeUnitName(std::static_pointer_cast<arrow::Time64Type>(type)->unit());
            break;
        case arrow::Type::DURATION: {
            auto dur_type = std::static_pointer_cast<arrow::DurationType>(type);
            desc.kind = QoreColumnarTypeKind::Duration;
            desc.column_type = QoreColumnarColumnType::Date;
            desc.time_unit = arrowTimeUnitName(dur_type->unit());
            break;
        }
        case arrow::Type::DECIMAL128: {
            auto dec_type = std::static_pointer_cast<arrow::Decimal128Type>(type);
            desc.kind = QoreColumnarTypeKind::Decimal128;
            desc.column_type = QoreColumnarColumnType::Number;
            desc.buffer_type = QoreBufferElementType::Decimal128;
            desc.precision = dec_type->precision();
            desc.scale = dec_type->scale();
            break;
        }
        case arrow::Type::DECIMAL256: {
            auto dec_type = std::static_pointer_cast<arrow::Decimal256Type>(type);
            desc.kind = QoreColumnarTypeKind::Number;
            desc.column_type = QoreColumnarColumnType::Number;
            desc.precision = dec_type->precision();
            desc.scale = dec_type->scale();
            break;
        }
        case arrow::Type::LIST:
            desc.kind = QoreColumnarTypeKind::List;
            desc.column_type = QoreColumnarColumnType::Auto;
            break;
        case arrow::Type::LARGE_LIST:
            desc.kind = QoreColumnarTypeKind::LargeList;
            desc.column_type = QoreColumnarColumnType::Auto;
            break;
        case arrow::Type::FIXED_SIZE_LIST:
            desc.kind = QoreColumnarTypeKind::FixedSizeList;
            desc.column_type = QoreColumnarColumnType::Auto;
            desc.fixed_size = std::static_pointer_cast<arrow::FixedSizeListType>(type)->list_size();
            break;
        case arrow::Type::STRUCT:
            desc.kind = QoreColumnarTypeKind::Struct;
            desc.column_type = QoreColumnarColumnType::Auto;
            break;
        case arrow::Type::MAP: {
            auto map_type = std::static_pointer_cast<arrow::MapType>(type);
            desc.kind = QoreColumnarTypeKind::Map;
            desc.column_type = QoreColumnarColumnType::Auto;
            desc.children.push_back(arrowTypeToColumnarDescriptor("key", map_type->key_type(), false, xsink));
            desc.children.push_back(arrowTypeToColumnarDescriptor("item", map_type->item_type(), true, xsink));
            return desc;
        }
        case arrow::Type::DICTIONARY: {
            auto dict_type = std::static_pointer_cast<arrow::DictionaryType>(type);
            desc.kind = QoreColumnarTypeKind::Dictionary;
            desc.column_type = QoreColumnarColumnType::Auto;
            desc.dictionary_index_type = dict_type->index_type()->ToString();
            desc.children.push_back(arrowTypeToColumnarDescriptor("dictionary", dict_type->value_type(), true,
                xsink));
            return desc;
        }
        case arrow::Type::NA:
        default:
            desc.kind = QoreColumnarTypeKind::Auto;
            desc.column_type = QoreColumnarColumnType::Auto;
            break;
    }

    for (int i = 0; i < type->num_fields(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame Arrow schema metadata")) {
            return desc;
        }
        auto child = type->field(i);
        desc.children.push_back(arrowTypeToColumnarDescriptor(qoreName(child->name(), xsink), child->type(),
            child->nullable(), xsink));
    }
    return desc;
}

static QoreColumnarTypeDescriptor arrowFieldToColumnarDescriptor(const std::shared_ptr<arrow::Field>& field,
        ExceptionSink* xsink) {
    return arrowTypeToColumnarDescriptor(qoreName(field->name(), xsink), field->type(), field->nullable(), xsink);
}

static void setArrowColumnarSchema(ColumnData& data, const std::shared_ptr<arrow::Field>& field,
        ExceptionSink* xsink) {
    data.columnar_schema = arrowFieldToColumnarDescriptor(field, xsink);
    data.columnar_schema.name = qoreName(field->name(), xsink);
    data.has_columnar_schema = !*xsink;
}

static bool arrowTypeIsNestedOrDictionary(const std::shared_ptr<arrow::DataType>& type) {
    switch (type->id()) {
        case arrow::Type::LIST:
        case arrow::Type::LARGE_LIST:
        case arrow::Type::FIXED_SIZE_LIST:
        case arrow::Type::STRUCT:
        case arrow::Type::MAP:
        case arrow::Type::DICTIONARY:
            return true;
        default:
            return false;
    }
}

void sliceExternalColumnRef(ColumnData& dest, const ColumnData& src, int64_t start, int64_t count) {
    if (src.external_column_kind != ExternalColumnKind::ARROW_CHUNKED_ARRAY || !src.external_column_owner) {
        dest.clearExternalColumnRef();
        return;
    }

    auto chunked = std::static_pointer_cast<arrow::ChunkedArray>(src.external_column_owner);
    if (start < 0 || count < 0 || start > chunked->length() || count > chunked->length() - start) {
        dest.clearExternalColumnRef();
        return;
    }

    auto sliced = chunked->Slice(start, count);
    if (!sliced || sliced->length() != count || !sliced->type()->Equals(chunked->type())) {
        dest.clearExternalColumnRef();
        return;
    }

    dest.setExternalColumnRef(ExternalColumnKind::ARROW_CHUNKED_ARRAY,
        std::shared_ptr<void>(sliced, static_cast<void*>(sliced.get())));
}

static std::shared_ptr<arrow::DataType> columnarDescriptorToArrowType(
        const QoreColumnarTypeDescriptor& desc, ExceptionSink* xsink);

static std::shared_ptr<arrow::Field> columnarDescriptorToArrowField(
        const QoreColumnarTypeDescriptor& desc, const std::string& fallback_name, ExceptionSink* xsink) {
    std::string name = arrowName(desc.name.empty() ? fallback_name : desc.name, xsink);
    if (*xsink) {
        return nullptr;
    }
    auto type = columnarDescriptorToArrowType(desc, xsink);
    if (!type) {
        return nullptr;
    }
    return arrow::field(name, type, desc.nullable);
}

static arrow::FieldVector columnarChildrenToArrowFields(const QoreColumnarTypeDescriptor& desc,
        ExceptionSink* xsink) {
    arrow::FieldVector fields;
    fields.reserve(desc.children.size());
    for (size_t i = 0; i < desc.children.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building Arrow schema children")) {
            return {};
        }
        auto child = columnarDescriptorToArrowField(desc.children[i],
            desc.children[i].name.empty() ? "item" : desc.children[i].name, xsink);
        if (!child) {
            return {};
        }
        fields.push_back(child);
    }
    return fields;
}

//! returns an Arrow decimal128 type, or raises an exception if the precision and scale are not supported by it
/** Arrow aborts the process for a decimal128 type with a precision outside of 1..38; a number column schema can have
    a greater precision (a decimal256 column, for example).
*/
static std::shared_ptr<arrow::DataType> columnarDecimalArrowType(const QoreColumnarTypeDescriptor& desc,
        int32_t precision, int32_t scale, ExceptionSink* xsink) {
    if (precision < 1 || precision > 38 || scale < 0 || scale > precision) {
        xsink->raiseException("DATAFRAME-IO-ERROR", "column '%s' has decimal precision %d and scale %d, which "
            "cannot be exported as an Arrow decimal128 (precision 1..38 and scale 0..precision)", desc.name.c_str(),
            precision, scale);
        return nullptr;
    }
    return arrow::decimal128(precision, scale);
}

static std::shared_ptr<arrow::DataType> columnarDescriptorToArrowType(
        const QoreColumnarTypeDescriptor& desc, ExceptionSink* xsink) {
    if (desc.buffer_type != QoreBufferElementType::Invalid
            && desc.kind != QoreColumnarTypeKind::Date
            && desc.kind != QoreColumnarTypeKind::Timestamp
            && desc.kind != QoreColumnarTypeKind::Duration
            && desc.kind != QoreColumnarTypeKind::Decimal128) {
        auto type = bufferElementTypeToArrowType(desc.buffer_type);
        if (type) {
            return type;
        }
    }

    switch (desc.kind) {
        case QoreColumnarTypeKind::Bool:
            return arrow::boolean();
        case QoreColumnarTypeKind::Int:
            return arrow::int64();
        case QoreColumnarTypeKind::Float:
            return arrow::float64();
        case QoreColumnarTypeKind::Number:
            return columnarDecimalArrowType(desc, desc.precision > 0 ? desc.precision : 38,
                desc.precision > 0 ? desc.scale : 10, xsink);
        case QoreColumnarTypeKind::String:
            return arrow::utf8();
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
            return arrow::timestamp(arrowTimeUnitFromName(desc.time_unit), desc.timezone);
        case QoreColumnarTypeKind::Duration:
            return arrow::duration(arrowTimeUnitFromName(desc.time_unit));
        case QoreColumnarTypeKind::Decimal128:
            return columnarDecimalArrowType(desc, desc.precision > 0 ? desc.precision : 38, desc.scale, xsink);
        case QoreColumnarTypeKind::Binary:
            return desc.fixed_size > 0 ? arrow::fixed_size_binary(desc.fixed_size) : arrow::binary();
        case QoreColumnarTypeKind::List: {
            auto child = desc.children.empty()
                ? arrow::field("item", arrow::utf8(), true)
                : columnarDescriptorToArrowField(desc.children[0], "item", xsink);
            return child ? arrow::list(child) : nullptr;
        }
        case QoreColumnarTypeKind::LargeList: {
            auto child = desc.children.empty()
                ? arrow::field("item", arrow::utf8(), true)
                : columnarDescriptorToArrowField(desc.children[0], "item", xsink);
            return child ? arrow::large_list(child) : nullptr;
        }
        case QoreColumnarTypeKind::FixedSizeList: {
            if (desc.fixed_size <= 0) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "fixed_size_list column '%s' requires a positive fixed_size", desc.name.c_str());
                return nullptr;
            }
            auto child = desc.children.empty()
                ? arrow::field("item", arrow::utf8(), true)
                : columnarDescriptorToArrowField(desc.children[0], "item", xsink);
            return child ? arrow::fixed_size_list(child, desc.fixed_size) : nullptr;
        }
        case QoreColumnarTypeKind::Struct: {
            auto fields = columnarChildrenToArrowFields(desc, xsink);
            if (*xsink) {
                return nullptr;
            }
            return arrow::struct_(fields);
        }
        case QoreColumnarTypeKind::Map: {
            auto key_type = desc.children.size() >= 1 ? columnarDescriptorToArrowType(desc.children[0], xsink)
                : arrow::utf8();
            if (!key_type || *xsink) {
                return nullptr;
            }
            auto item_type = desc.children.size() >= 2 ? columnarDescriptorToArrowType(desc.children[1], xsink)
                : arrow::utf8();
            if (!item_type || *xsink) {
                return nullptr;
            }
            return arrow::map(key_type, item_type);
        }
        case QoreColumnarTypeKind::Dictionary:
            if (!desc.children.empty()) {
                return columnarDescriptorToArrowType(desc.children[0], xsink);
            }
            return arrow::utf8();
        case QoreColumnarTypeKind::Auto:
        default:
            break;
    }

    switch (desc.column_type) {
        case QoreColumnarColumnType::Bool:
            return arrow::boolean();
        case QoreColumnarColumnType::Int:
            return arrow::int64();
        case QoreColumnarColumnType::Float:
            return arrow::float64();
        case QoreColumnarColumnType::Number:
            return columnarDecimalArrowType(desc, desc.precision > 0 ? desc.precision : 38,
                desc.precision > 0 ? desc.scale : 10, xsink);
        case QoreColumnarColumnType::String:
            return arrow::utf8();
        case QoreColumnarColumnType::Date:
            return arrow::timestamp(arrow::TimeUnit::MICRO);
        case QoreColumnarColumnType::Binary:
            return arrow::binary();
        case QoreColumnarColumnType::Auto:
        default:
            return arrow::utf8();
    }
}

//! returns the quotient of a division by a positive divisor rounded down (toward negative infinity)
/** A negative dividend a is divided as ~a (-a - 1, which is not negative), and the quotient is complemented back:
    floor(a / b) = ~(~a / b); one unsigned division (by a constant where it is inlined with a constant divisor, as
    at every call here), with no remainder or branch.
*/
static inline int64_t floorDiv(int64_t a, int64_t b) {
    uint64_t sign = static_cast<uint64_t>(a >> 63);
    return static_cast<int64_t>(((static_cast<uint64_t>(a) ^ sign) / static_cast<uint64_t>(b)) ^ sign);
}

static QoreValue arrowScalarToQore(const std::shared_ptr<arrow::Array>& array,
        int64_t index, ExceptionSink* xsink) {
    if (array->IsNull(index)) {
        return QoreValue();
    }

    switch (array->type_id()) {
        case arrow::Type::BOOL:
            return std::static_pointer_cast<arrow::BooleanArray>(array)->Value(index);
        case arrow::Type::INT8:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::Int8Array>(array)->Value(index));
        case arrow::Type::INT16:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::Int16Array>(array)->Value(index));
        case arrow::Type::INT32:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::Int32Array>(array)->Value(index));
        case arrow::Type::INT64:
            return std::static_pointer_cast<arrow::Int64Array>(array)->Value(index);
        case arrow::Type::UINT8:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::UInt8Array>(array)->Value(index));
        case arrow::Type::UINT16:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::UInt16Array>(array)->Value(index));
        case arrow::Type::UINT32:
            return static_cast<int64_t>(std::static_pointer_cast<arrow::UInt32Array>(array)->Value(index));
        case arrow::Type::UINT64: {
            uint64_t v = std::static_pointer_cast<arrow::UInt64Array>(array)->Value(index);
            if (v > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                return new QoreNumberNode(std::to_string(v).c_str());
            }
            return static_cast<int64_t>(v);
        }
        case arrow::Type::HALF_FLOAT: {
            uint16_t raw = std::static_pointer_cast<arrow::HalfFloatArray>(array)->Value(index);
            return static_cast<double>(arrow::util::Float16::FromBits(raw).ToFloat());
        }
        case arrow::Type::FLOAT:
            return static_cast<double>(std::static_pointer_cast<arrow::FloatArray>(array)->Value(index));
        case arrow::Type::DOUBLE:
            return std::static_pointer_cast<arrow::DoubleArray>(array)->Value(index);
        case arrow::Type::STRING: {
            auto str_array = std::static_pointer_cast<arrow::StringArray>(array);
            auto val = str_array->GetView(index);
            return new QoreStringNode(val.data(), val.size(), QCS_UTF8);
        }
        case arrow::Type::LARGE_STRING: {
            auto str_array = std::static_pointer_cast<arrow::LargeStringArray>(array);
            auto val = str_array->GetView(index);
            return new QoreStringNode(val.data(), val.size(), QCS_UTF8);
        }
        case arrow::Type::BINARY: {
            auto bin_array = std::static_pointer_cast<arrow::BinaryArray>(array);
            auto val = bin_array->GetView(index);
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            bin->append(val.data(), val.size());
            return bin.release();
        }
        case arrow::Type::LARGE_BINARY: {
            auto bin_array = std::static_pointer_cast<arrow::LargeBinaryArray>(array);
            auto val = bin_array->GetView(index);
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            bin->append(val.data(), val.size());
            return bin.release();
        }
        case arrow::Type::FIXED_SIZE_BINARY: {
            auto bin_array = std::static_pointer_cast<arrow::FixedSizeBinaryArray>(array);
            auto val = bin_array->GetView(index);
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            bin->append(val.data(), val.size());
            return bin.release();
        }
        case arrow::Type::DATE32: {
            int32_t days = std::static_pointer_cast<arrow::Date32Array>(array)->Value(index);
            return DateTimeNode::makeAbsolute(currentTZ(), static_cast<int64_t>(days) * 86400, 0);
        }
        case arrow::Type::DATE64: {
            int64_t ms = std::static_pointer_cast<arrow::Date64Array>(array)->Value(index);
            return DateTimeNode::makeAbsolute(currentTZ(), ms / 1000, (ms % 1000) * 1000);
        }
        case arrow::Type::TIMESTAMP: {
            auto ts_array = std::static_pointer_cast<arrow::TimestampArray>(array);
            auto ts_type = std::static_pointer_cast<arrow::TimestampType>(array->type());
            int64_t val = ts_array->Value(index);
            const AbstractQoreZoneInfo* zone = currentTZ();
            if (!ts_type->timezone().empty()) {
                zone = find_create_timezone(ts_type->timezone().c_str(), xsink);
                if (*xsink) {
                    return QoreValue();
                }
            }
            int64_t secs = 0;
            int us = 0;
            switch (ts_type->unit()) {
                case arrow::TimeUnit::SECOND:
                    secs = val;
                    break;
                case arrow::TimeUnit::MILLI:
                    secs = val / 1000;
                    us = (val % 1000) * 1000;
                    break;
                case arrow::TimeUnit::MICRO:
                    secs = val / 1000000;
                    us = val % 1000000;
                    break;
                case arrow::TimeUnit::NANO: {
                    // rounded down to the microsecond, as an export rounds a date down to the time unit (qore#6102)
                    int64_t micros = floorDiv(val, 1000);
                    secs = micros / 1000000;
                    us = micros % 1000000;
                    break;
                }
            }
            return DateTimeNode::makeAbsolute(zone, secs, us);
        }
        case arrow::Type::DURATION: {
            auto dur_array = std::static_pointer_cast<arrow::DurationArray>(array);
            auto dur_type = std::static_pointer_cast<arrow::DurationType>(array->type());
            int64_t val = dur_array->Value(index);
            int64_t secs = 0;
            int us = 0;
            switch (dur_type->unit()) {
                case arrow::TimeUnit::SECOND:
                    secs = val;
                    break;
                case arrow::TimeUnit::MILLI:
                    secs = val / 1000;
                    us = (val % 1000) * 1000;
                    break;
                case arrow::TimeUnit::MICRO:
                    secs = val / 1000000;
                    us = val % 1000000;
                    break;
                case arrow::TimeUnit::NANO:
                    secs = val / 1000000000;
                    us = (val % 1000000000) / 1000;
                    break;
            }
            // the duration is made of days and seconds; a duration of more days than an int holds (about 5.9 million
            // years) cannot be a Qore duration (qore#6107)
            if (secs / 86400 > std::numeric_limits<int>::max() || secs / 86400 < std::numeric_limits<int>::min()) {
                xsink->raiseException("DATAFRAME-IO-ERROR", "the Arrow duration of " QLLD " %s is too long for a "
                    "Qore duration, whose days are an int", static_cast<int64>(val),
                    arrowTimeUnitName(dur_type->unit()).c_str());
                return QoreValue();
            }
            return dataFrameMakeDuration(secs, us);
        }
        case arrow::Type::DECIMAL128: {
            auto dec_array = std::static_pointer_cast<arrow::Decimal128Array>(array);
            auto dec_type = std::static_pointer_cast<arrow::Decimal128Type>(array->type());
            arrow::Decimal128 dec_val(dec_array->GetValue(index));
            return new QoreNumberNode(dec_val.ToString(dec_type->scale()).c_str());
        }
        case arrow::Type::DECIMAL256: {
            auto dec_array = std::static_pointer_cast<arrow::Decimal256Array>(array);
            auto dec_type = std::static_pointer_cast<arrow::Decimal256Type>(array->type());
            arrow::Decimal256 dec_val(dec_array->GetValue(index));
            return new QoreNumberNode(dec_val.ToString(dec_type->scale()).c_str());
        }
        case arrow::Type::STRUCT: {
            auto struct_array = std::static_pointer_cast<arrow::StructArray>(array);
            auto struct_type = struct_array->type();
            ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);
            for (int i = 0; i < struct_type->num_fields(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting Arrow struct value")) {
                    return QoreValue();
                }
                QoreValue child_val = arrowScalarToQore(struct_array->field(i), index, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                // a field name with a NUL character cannot be a hash key; the value cannot be read to a hash
                std::string name_buf;
                const std::string& field_name = qoreNameRef(struct_type->field(i)->name(), name_buf, xsink);
                if (*xsink || QoreHashNode::checkKey(field_name.data(), field_name.size(), "DATAFRAME-IO-ERROR",
                        "struct field name", xsink)) {
                    child_val.discard(xsink);
                    return QoreValue();
                }
                if (hash->setKeyValue(field_name.c_str(), child_val, xsink)) {
                    return QoreValue();
                }
            }
            return hash.release();
        }
        case arrow::Type::LIST: {
            auto list_array = std::static_pointer_cast<arrow::ListArray>(array);
            auto values = list_array->values();
            int64_t start = list_array->value_offset(index);
            int64_t length = list_array->value_length(index);
            ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
            for (int64_t i = 0; i < length; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting Arrow list value")) {
                    return QoreValue();
                }
                QoreValue elem = arrowScalarToQore(values, start + i, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                list->push(elem, xsink);
            }
            return list.release();
        }
        case arrow::Type::LARGE_LIST: {
            auto list_array = std::static_pointer_cast<arrow::LargeListArray>(array);
            auto values = list_array->values();
            int64_t start = list_array->value_offset(index);
            int64_t length = list_array->value_length(index);
            ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
            for (int64_t i = 0; i < length; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting Arrow large_list value")) {
                    return QoreValue();
                }
                QoreValue elem = arrowScalarToQore(values, start + i, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                list->push(elem, xsink);
            }
            return list.release();
        }
        case arrow::Type::FIXED_SIZE_LIST: {
            auto list_array = std::static_pointer_cast<arrow::FixedSizeListArray>(array);
            auto values = list_array->values();
            int64_t start = list_array->value_offset(index);
            int64_t length = list_array->value_length(index);
            ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
            for (int64_t i = 0; i < length; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting Arrow fixed_size_list value")) {
                    return QoreValue();
                }
                QoreValue elem = arrowScalarToQore(values, start + i, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                list->push(elem, xsink);
            }
            return list.release();
        }
        case arrow::Type::MAP: {
            auto map_array = std::static_pointer_cast<arrow::MapArray>(array);
            auto keys = map_array->keys();
            auto items = map_array->items();
            int64_t start = map_array->value_offset(index);
            int64_t length = map_array->value_length(index);
            ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);
            for (int64_t i = 0; i < length; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting Arrow map value")) {
                    return QoreValue();
                }
                ValueHolder key_val(arrowScalarToQore(keys, start + i, xsink), xsink);
                if (*xsink) {
                    return QoreValue();
                }
                // a hash key is in the default encoding; a key that it cannot represent raises
                // DATAFRAME-ENCODING-ERROR, as a column or field name does (qore#6100)
                std::string key_buf;
                const char* key;
                size_t key_len;
                // a string read from Arrow is in UTF-8; a short string is stored in the value, with no string node
                QoreStringDataHelper key_data(*key_val);
                if (key_data && key_data.getEncoding() == QCS_UTF8 && QCS_DEFAULT == QCS_UTF8) {
                    key = key_data.c_str();
                    key_len = key_data.size();
                } else {
                    if (key_data && key_data.getEncoding() == QCS_UTF8) {
                        dataFrameConvertFromUtf8(std::string(key_data.c_str(), key_data.size()), QCS_DEFAULT,
                            key_buf, xsink);
                    } else {
                        QoreStringValueHelper key_str(*key_val, QCS_DEFAULT, xsink);
                        key_buf = dataFrameStdString(*key_str);
                    }
                    key = key_buf.c_str();
                    key_len = key_buf.size();
                }
                // a map key with a NUL character cannot be a hash key; the value cannot be read to a hash
                if (*xsink || QoreHashNode::checkKey(key, key_len, "DATAFRAME-IO-ERROR", "map key", xsink)) {
                    return QoreValue();
                }
                QoreValue item_val = arrowScalarToQore(items, start + i, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                hash->setKeyValue(key, item_val, xsink);
            }
            return hash.release();
        }
        case arrow::Type::DICTIONARY: {
            auto dict_array = std::static_pointer_cast<arrow::DictionaryArray>(array);
            ValueHolder idx_val(arrowScalarToQore(dict_array->indices(), index, xsink), xsink);
            if (*xsink || idx_val->isNothing()) {
                return QoreValue();
            }
            int64_t dict_index = idx_val->getAsBigInt();
            auto dictionary = dict_array->dictionary();
            if (dict_index < 0 || dict_index >= dictionary->length()) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "Arrow dictionary index " QLLD " out of range (0.." QLLD ")",
                    (int64)dict_index, (int64)(dictionary->length() - 1));
                return QoreValue();
            }
            return arrowScalarToQore(dictionary, dict_index, xsink);
        }
        case arrow::Type::NA:
            return QoreValue();
        default:
            break;
    }

    auto scalar_result = array->GetScalar(index);
    if (!scalar_result.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error reading Arrow scalar: %s", scalar_result.status().ToString().c_str());
        return QoreValue();
    }
    return new QoreStringNode(scalar_result.ValueOrDie()->ToString());
}

//! returns the error of a date or duration that does not fit in an int64 of the given time unit, out of line, as it
//! is rare
__attribute__((noinline, cold)) static arrow::Status arrowTimeOverflow(const DateTimeNode* dt, const char* unit) {
    QoreString desc;
    if (dt->isRelative()) {
        // the parts of a duration, as the string form of a relative date runs them together (qore#6116); they are
        // read with getInfo(), as DateTime::getYear() returns a short, which cannot hold the years of a long one
        qore_tm parts;
        dt->getInfo(parts);
        desc.sprintf("the duration of %d years, %d months, %d days, %d hours, %d minutes, %d seconds and %d "
            "microseconds", parts.year, parts.month, parts.day, parts.hour, parts.minute, parts.second, parts.us);
    } else {
        QoreStringValueHelper str(dt);
        desc.sprintf("the date %s", str->c_str());
    }
    return arrow::Status::Invalid(desc.c_str(), " cannot be stored in ", unit, " in an int64");
}

//! raises an exception if a value that is not NOTHING or NULL is not of the Qore type of its Arrow type
/** The Arrow type of a column can come from a schema (a ColumnarResult schema kept by the column, for example), so
    a value is checked before it is handled as the type (qore#6214).
*/
static bool checkArrowValueType(QoreValue val, qore_type_t expected, const char* expected_name,
        const std::shared_ptr<arrow::DataType>& type, ExceptionSink* xsink) {
    // the expected types are all held in nodes; the node type is read inline
    if (val.isPointer() && val.getPtr()->getType() == expected) {
        return true;
    }
    xsink->raiseException("DATAFRAME-IO-ERROR", "expected %s for Arrow %s value, got %s", expected_name,
        type->ToString().c_str(), val.getFullTypeName());
    return false;
}

static bool appendToArrowBuilder(arrow::ArrayBuilder* builder,
        const std::shared_ptr<arrow::DataType>& type, QoreValue val, ExceptionSink* xsink) {
    if (val.isNullOrNothing()) {
        auto status = builder->AppendNull();
        if (!status.ok()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "failed to append Arrow null: %s", status.ToString().c_str());
            return false;
        }
        return true;
    }

    arrow::Status status;
    switch (type->id()) {
        case arrow::Type::BOOL:
            status = static_cast<arrow::BooleanBuilder*>(builder)->Append(val.getAsBool());
            break;
        case arrow::Type::INT8:
            status = static_cast<arrow::Int8Builder*>(builder)->Append(static_cast<int8_t>(val.getAsBigInt()));
            break;
        case arrow::Type::INT16:
            status = static_cast<arrow::Int16Builder*>(builder)->Append(static_cast<int16_t>(val.getAsBigInt()));
            break;
        case arrow::Type::INT32:
            status = static_cast<arrow::Int32Builder*>(builder)->Append(static_cast<int32_t>(val.getAsBigInt()));
            break;
        case arrow::Type::INT64:
            status = static_cast<arrow::Int64Builder*>(builder)->Append(val.getAsBigInt());
            break;
        case arrow::Type::UINT8:
            status = static_cast<arrow::UInt8Builder*>(builder)->Append(static_cast<uint8_t>(val.getAsBigInt()));
            break;
        case arrow::Type::UINT16:
            status = static_cast<arrow::UInt16Builder*>(builder)->Append(static_cast<uint16_t>(val.getAsBigInt()));
            break;
        case arrow::Type::UINT32:
            status = static_cast<arrow::UInt32Builder*>(builder)->Append(static_cast<uint32_t>(val.getAsBigInt()));
            break;
        case arrow::Type::UINT64: {
            uint64_t uv = 0;
            if (val.getType() == NT_NUMBER) {
                QoreStringValueHelper str(val);
                uv = strtoull(str->c_str(), nullptr, 10);
            } else {
                uv = static_cast<uint64_t>(val.getAsBigInt());
            }
            status = static_cast<arrow::UInt64Builder*>(builder)->Append(uv);
            break;
        }
        case arrow::Type::HALF_FLOAT:
            status = static_cast<arrow::HalfFloatBuilder*>(builder)->Append(
                arrow::util::Float16::FromFloat(static_cast<float>(val.getAsFloat())).bits());
            break;
        case arrow::Type::FLOAT:
            status = static_cast<arrow::FloatBuilder*>(builder)->Append(static_cast<float>(val.getAsFloat()));
            break;
        case arrow::Type::DOUBLE:
            status = static_cast<arrow::DoubleBuilder*>(builder)->Append(val.getAsFloat());
            break;
        // an Arrow string is in UTF-8 (a hash key written as a map key, for example, is in the default encoding)
        case arrow::Type::STRING:
        case arrow::Type::LARGE_STRING: {
            // a UTF-8 string, the usual value, is appended with no conversion and no call to QoreValue::getType()
            auto append = [&](const char* data, size_t len) {
                status = type->id() == arrow::Type::STRING
                    ? static_cast<arrow::StringBuilder*>(builder)->Append(data, len)
                    : static_cast<arrow::LargeStringBuilder*>(builder)->Append(data, len);
            };
            // note: safe; a value in a node (isPointer()) is never an inline short string, which is handled below
            const QoreStringNode* node = val.isPointer() && val.getPtr()->getType() == NT_STRING
                ? static_cast<const QoreStringNode*>(val.getPtr()) : nullptr;
            if (node && node->getEncoding() == QCS_UTF8) {
                append(node->c_str(), node->size());
            } else if (val.isShortString()) {
                // a short string is always in UTF-8
                QoreStringDataHelper str(val);
                append(str.c_str(), str.size());
            } else {
                QoreStringValueHelper str(val, QCS_UTF8, xsink);
                if (*xsink) {
                    return false;
                }
                append(str->c_str(), str->size());
            }
            break;
        }
        case arrow::Type::BINARY: {
            if (!checkArrowValueType(val, NT_BINARY, "binary", type, xsink)) {
                return false;
            }
            const BinaryNode* bin = val.get<const BinaryNode>();
            status = bin ? static_cast<arrow::BinaryBuilder*>(builder)->Append(
                static_cast<const uint8_t*>(bin->getPtr()), bin->size()) : builder->AppendNull();
            break;
        }
        case arrow::Type::LARGE_BINARY: {
            if (!checkArrowValueType(val, NT_BINARY, "binary", type, xsink)) {
                return false;
            }
            const BinaryNode* bin = val.get<const BinaryNode>();
            status = bin ? static_cast<arrow::LargeBinaryBuilder*>(builder)->Append(
                static_cast<const uint8_t*>(bin->getPtr()), bin->size()) : builder->AppendNull();
            break;
        }
        case arrow::Type::FIXED_SIZE_BINARY: {
            if (!checkArrowValueType(val, NT_BINARY, "binary", type, xsink)) {
                return false;
            }
            const BinaryNode* bin = val.get<const BinaryNode>();
            if (!bin) {
                status = builder->AppendNull();
                break;
            }
            auto fsb_type = std::static_pointer_cast<arrow::FixedSizeBinaryType>(type);
            if (static_cast<int>(bin->size()) != fsb_type->byte_width()) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "fixed_size_binary expects %d bytes, got %d",
                    fsb_type->byte_width(), static_cast<int>(bin->size()));
                return false;
            }
            status = static_cast<arrow::FixedSizeBinaryBuilder*>(builder)->Append(
                static_cast<const uint8_t*>(bin->getPtr()));
            break;
        }
        case arrow::Type::DATE32:
        case arrow::Type::DATE64:
        case arrow::Type::TIMESTAMP: {
            if (!checkArrowValueType(val, NT_DATE, "date", type, xsink)) {
                return false;
            }
            const DateTimeNode* dt = val.get<const DateTimeNode>();
            if (!dt) {
                status = builder->AppendNull();
                break;
            }
            // the microseconds since the epoch (or of a duration), with no overflow: a date or duration that does
            // not fit in an int64 of the unit of the column raises an error instead of wrapping (qore#6102)
            int64 micros;
            // the unit in which the value does not fit, if it does not
            const char* overflow = dt->getEpochMicrosecondsUTCChecked(micros) ? nullptr : "microseconds";
            int64_t ts_val = 0;
            if (!overflow) {
                switch (type->id() == arrow::Type::TIMESTAMP
                        ? std::static_pointer_cast<arrow::TimestampType>(type)->unit() : arrow::TimeUnit::MILLI) {
                    case arrow::TimeUnit::SECOND:
                        ts_val = floorDiv(micros, 1000000);
                        break;
                    case arrow::TimeUnit::MILLI:
                        ts_val = floorDiv(micros, 1000);
                        break;
                    case arrow::TimeUnit::MICRO:
                        ts_val = micros;
                        break;
                    case arrow::TimeUnit::NANO:
                        // a date after 2262 or before 1677 does not fit in an int64 of nanoseconds
                        if (__builtin_mul_overflow(micros, static_cast<int64_t>(1000), &ts_val)) {
                            overflow = "nanoseconds";
                        }
                        break;
                }
            }
            // one call of each builder, which is inlined
            if (overflow) {
                status = arrowTimeOverflow(dt, overflow);
            } else if (type->id() == arrow::Type::DATE32) {
                // the days since the epoch, rounded down for a date before 1970 that is not at midnight UTC
                status = static_cast<arrow::Date32Builder*>(builder)->Append(
                    static_cast<int32_t>(floorDiv(micros, 86400000000ll)));
            } else if (type->id() == arrow::Type::DATE64) {
                // the milliseconds since the epoch
                status = static_cast<arrow::Date64Builder*>(builder)->Append(ts_val);
            } else {
                status = static_cast<arrow::TimestampBuilder*>(builder)->Append(ts_val);
            }
            break;
        }
        case arrow::Type::DURATION: {
            if (!checkArrowValueType(val, NT_DATE, "date", type, xsink)) {
                return false;
            }
            const DateTimeNode* dt = val.get<const DateTimeNode>();
            if (!dt) {
                status = builder->AppendNull();
                break;
            }
            auto dur_type = std::static_pointer_cast<arrow::DurationType>(type);
            // the whole duration in microseconds, with no overflow (qore#6102); a duration in seconds or
            // milliseconds is truncated toward zero, as by DateTime::getRelativeSeconds()
            int64 micros;
            // the unit in which the value does not fit, if it does not
            const char* overflow = dt->getEpochMicrosecondsUTCChecked(micros) ? nullptr : "microseconds";
            int64_t dv = 0;
            if (!overflow) {
                switch (dur_type->unit()) {
                    case arrow::TimeUnit::SECOND:
                        dv = micros / 1000000;
                        break;
                    case arrow::TimeUnit::MILLI:
                        dv = micros / 1000;
                        break;
                    case arrow::TimeUnit::MICRO:
                        dv = micros;
                        break;
                    case arrow::TimeUnit::NANO:
                        if (__builtin_mul_overflow(micros, static_cast<int64_t>(1000), &dv)) {
                            overflow = "nanoseconds";
                        }
                        break;
                }
            }
            // one call of the builder, which is inlined
            status = overflow ? arrowTimeOverflow(dt, overflow)
                : static_cast<arrow::DurationBuilder*>(builder)->Append(dv);
            break;
        }
        case arrow::Type::DECIMAL128: {
            auto dec_type = std::static_pointer_cast<arrow::Decimal128Type>(type);
            std::string str;
            if (qoreDecimalValueString(val, dec_type->precision(), dec_type->scale(), str, xsink)) {
                return false;
            }
            arrow::Decimal128 dec_val;
            int32_t out_precision = 0;
            int32_t out_scale = 0;
            // the whole string is parsed, so a value with a NUL character is not a decimal number
            auto parse_status = arrow::Decimal128::FromString(str, &dec_val, &out_precision, &out_scale);
            if (!parse_status.ok()) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "failed to parse decimal128 value '%s': %s", str.c_str(), parse_status.ToString().c_str());
                return false;
            }
            if (out_scale != dec_type->scale()) {
                auto rescale_result = dec_val.Rescale(out_scale, dec_type->scale());
                if (!rescale_result.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "failed to rescale decimal128 value: %s",
                        rescale_result.status().ToString().c_str());
                    return false;
                }
                dec_val = std::move(rescale_result).ValueUnsafe();
            }
            status = static_cast<arrow::Decimal128Builder*>(builder)->Append(dec_val);
            break;
        }
        case arrow::Type::STRUCT: {
            auto struct_builder = static_cast<arrow::StructBuilder*>(builder);
            auto struct_type = std::static_pointer_cast<arrow::StructType>(type);
            const QoreHashNode* hash = val.isPointer() && val.getPtr()->getType() == NT_HASH
                ? val.get<const QoreHashNode>() : nullptr;
            if (!hash) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "expected hash for Arrow struct value, got %s", val.getFullTypeName());
                return false;
            }
            status = struct_builder->Append();
            if (!status.ok()) {
                break;
            }
            for (int i = 0; i < struct_type->num_fields(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "building Arrow struct value")) {
                    return false;
                }
                auto child_field = struct_type->field(i);
                // the value of a field is the value of the key of the field name in the hash; a field name with a NUL
                // character cannot be a key, and would otherwise select the value of another key
                std::string name_buf;
                const std::string& field_name = qoreNameRef(child_field->name(), name_buf, xsink);
                if (*xsink || QoreHashNode::checkKey(field_name.data(), field_name.size(), xsink)) {
                    return false;
                }
                if (!appendToArrowBuilder(struct_builder->child_builder(i).get(), child_field->type(),
                        hash->getKeyValue(field_name.c_str()), xsink)) {
                    return false;
                }
            }
            return true;
        }
        case arrow::Type::LIST:
        case arrow::Type::LARGE_LIST:
        case arrow::Type::FIXED_SIZE_LIST: {
            const QoreListNode* qlist = val.isPointer() && val.getPtr()->getType() == NT_LIST
                ? val.get<const QoreListNode>() : nullptr;
            if (!qlist) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "expected list for Arrow list value, got %s", val.getFullTypeName());
                return false;
            }
            arrow::ArrayBuilder* value_builder = nullptr;
            std::shared_ptr<arrow::DataType> value_type;
            if (type->id() == arrow::Type::LIST) {
                auto list_builder = static_cast<arrow::ListBuilder*>(builder);
                status = list_builder->Append();
                value_builder = list_builder->value_builder();
                value_type = std::static_pointer_cast<arrow::ListType>(type)->value_type();
            } else if (type->id() == arrow::Type::LARGE_LIST) {
                auto list_builder = static_cast<arrow::LargeListBuilder*>(builder);
                status = list_builder->Append();
                value_builder = list_builder->value_builder();
                value_type = std::static_pointer_cast<arrow::LargeListType>(type)->value_type();
            } else {
                auto list_builder = static_cast<arrow::FixedSizeListBuilder*>(builder);
                auto list_type = std::static_pointer_cast<arrow::FixedSizeListType>(type);
                if (static_cast<int32_t>(qlist->size()) != list_type->list_size()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "fixed_size_list expects %d elements, got %d",
                        list_type->list_size(), static_cast<int>(qlist->size()));
                    return false;
                }
                status = list_builder->Append();
                value_builder = list_builder->value_builder();
                value_type = list_type->value_type();
            }
            if (!status.ok()) {
                break;
            }
            for (size_t i = 0; i < qlist->size(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "building Arrow list value")) {
                    return false;
                }
                if (!appendToArrowBuilder(value_builder, value_type, qlist->retrieveEntry(i), xsink)) {
                    return false;
                }
            }
            return true;
        }
        case arrow::Type::MAP: {
            auto map_builder = static_cast<arrow::MapBuilder*>(builder);
            auto map_type = std::static_pointer_cast<arrow::MapType>(type);
            const QoreHashNode* hash = val.isPointer() && val.getPtr()->getType() == NT_HASH
                ? val.get<const QoreHashNode>() : nullptr;
            if (!hash) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "expected hash for Arrow map value, got %s", val.getFullTypeName());
                return false;
            }
            status = map_builder->Append();
            if (!status.ok()) {
                break;
            }
            ConstHashIterator hi(hash);
            size_t i = 0;
            while (hi.next()) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "building Arrow map value")) {
                    return false;
                }
                SimpleRefHolder<QoreStringNode> key_str(new QoreStringNode(hi.getKey()));
                if (!appendToArrowBuilder(map_builder->key_builder(), map_type->key_type(), QoreValue(*key_str),
                        xsink)
                        || !appendToArrowBuilder(map_builder->item_builder(), map_type->item_type(), hi.get(),
                            xsink)) {
                    return false;
                }
                ++i;
            }
            return true;
        }
        case arrow::Type::NA:
            status = builder->AppendNull();
            break;
        default:
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "unsupported Arrow type for DataFrame export: %s", type->ToString().c_str());
            return false;
    }

    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "failed to append Arrow value: %s", status.ToString().c_str());
        return false;
    }
    return true;
}

static QoreBufferNode* tryArrowFixedWidthColumnToDenseBuffer(
        const std::shared_ptr<arrow::ChunkedArray>& arr,
        const std::shared_ptr<arrow::Field>& field,
        ExceptionSink* xsink) {
    if (arr->num_chunks() != 1) {
        return nullptr;
    }

    QoreBufferElementType element_type = arrowTypeToDenseBufferElementType(arr->type());
    if (element_type == QoreBufferElementType::Invalid) {
        return nullptr;
    }

    std::shared_ptr<arrow::Array> chunk = arr->chunk(0);
    std::shared_ptr<arrow::ArrayData> data = chunk->data();
    if (!data || data->buffers.size() < 2 || !data->buffers[1]) {
        // the name is in UTF-8, the encoding of Arrow names (qore#6100)
        QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
        desc->sprintf("Arrow column '%s' has no fixed-width data buffer", field->name().c_str());
        xsink->raiseException("DATAFRAME-IO-ERROR", desc);
        return nullptr;
    }

    const uint8_t* validity = data->buffers[0] ? data->buffers[0]->data() : nullptr;
    const uint8_t* values = data->buffers[1]->data();
    bool nullable = field->nullable() || chunk->null_count() > 0 || validity;
    std::shared_ptr<const void> owner(chunk, static_cast<const void*>(chunk.get()));
    if (element_type == QoreBufferElementType::Decimal128) {
        auto decimal_type = std::static_pointer_cast<arrow::Decimal128Type>(arr->type());
        return QoreBufferNode::wrapExternalStorage(element_type, nullable, static_cast<size_t>(chunk->offset()),
            static_cast<size_t>(chunk->length()), values, validity, std::move(owner), chunk->null_count(),
            decimal_type->precision(), decimal_type->scale(), xsink);
    }
    return QoreBufferNode::wrapExternalStorage(element_type, nullable, static_cast<size_t>(chunk->offset()),
        static_cast<size_t>(chunk->length()), values, validity, std::move(owner), chunk->null_count(), xsink);
}

template <typename ArrowArray, typename StoreValue, typename StoreNull>
static bool copyArrowChunks(const std::shared_ptr<arrow::ChunkedArray>& arr, ColumnData& cd,
        ExceptionSink* xsink, const char* action, StoreValue store_value, StoreNull store_null) {
    int64_t idx = 0;
    for (int c = 0; c < arr->num_chunks(); ++c) {
        auto chunk = std::static_pointer_cast<ArrowArray>(arr->chunk(c));
        for (int64_t i = 0; i < chunk->length(); ++i) {
            if (checkParquetCancel(idx, action, xsink)) {
                return false;
            }
            if (chunk->IsNull(i)) {
                cd.null_mask[idx] = 1;
                store_null(cd, idx);
            } else {
                store_value(cd, idx, *chunk, i);
            }
            ++idx;
        }
    }
    return true;
}

// Convert an Arrow ChunkedArray to a DataFrame Column
static std::shared_ptr<ColumnData> arrowColumnToDF(
        const std::shared_ptr<arrow::ChunkedArray>& arr,
        const std::shared_ptr<arrow::Field>& field,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreBufferNode> dense_buffer(tryArrowFixedWidthColumnToDenseBuffer(arr, field, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (dense_buffer) {
        auto cd = arrowTypeUsesMicrosecondInt64Buffer(arr->type())
            ? buildColumnDataFromTemporalBuffer(*dense_buffer, xsink)
            : buildColumnDataFromBuffer(*dense_buffer, xsink);
        if (cd) {
            setArrowColumnarSchema(*cd, field, xsink);
        }
        return cd;
    }

    auto cd = std::make_shared<ColumnData>();
    int64_t n = arr->length();
    cd->n_rows = n;
    cd->null_mask.resize(n, 0);

    // Determine type from Arrow type
    auto arrow_type = arr->type();

    if (arrow_type->id() == arrow::Type::INT64 || arrow_type->id() == arrow::Type::INT32
            || arrow_type->id() == arrow::Type::INT16 || arrow_type->id() == arrow::Type::INT8) {
        cd->type = ColumnType::INT64;
        cd->int_data.resize(n);
        auto store_null = [](ColumnData& data, int64_t idx) { data.int_data[idx] = 0; };
        bool ok = true;
        switch (arrow_type->id()) {
            case arrow::Type::INT64:
                ok = copyArrowChunks<arrow::Int64Array>(arr, *cd, xsink, "converting Arrow int64 column",
                    [](ColumnData& data, int64_t idx, const arrow::Int64Array& chunk, int64_t i) {
                        data.int_data[idx] = chunk.Value(i);
                    }, store_null);
                break;
            case arrow::Type::INT32:
                ok = copyArrowChunks<arrow::Int32Array>(arr, *cd, xsink, "converting Arrow int32 column",
                    [](ColumnData& data, int64_t idx, const arrow::Int32Array& chunk, int64_t i) {
                        data.int_data[idx] = chunk.Value(i);
                    }, store_null);
                break;
            case arrow::Type::INT16:
                ok = copyArrowChunks<arrow::Int16Array>(arr, *cd, xsink, "converting Arrow int16 column",
                    [](ColumnData& data, int64_t idx, const arrow::Int16Array& chunk, int64_t i) {
                        data.int_data[idx] = chunk.Value(i);
                    }, store_null);
                break;
            case arrow::Type::INT8:
                ok = copyArrowChunks<arrow::Int8Array>(arr, *cd, xsink, "converting Arrow int8 column",
                    [](ColumnData& data, int64_t idx, const arrow::Int8Array& chunk, int64_t i) {
                        data.int_data[idx] = chunk.Value(i);
                    }, store_null);
                break;
            default:
                break;
        }
        if (!ok) {
            return nullptr;
        }
    } else if (arrow_type->id() == arrow::Type::DOUBLE
            || arrow_type->id() == arrow::Type::FLOAT) {
        cd->type = ColumnType::FLOAT64;
        cd->float_data.resize(n);
        auto store_null = [](ColumnData& data, int64_t idx) {
            data.float_data(idx) = std::numeric_limits<double>::quiet_NaN();
        };
        bool ok = true;
        if (arrow_type->id() == arrow::Type::DOUBLE) {
            ok = copyArrowChunks<arrow::DoubleArray>(arr, *cd, xsink, "converting Arrow double column",
                [](ColumnData& data, int64_t idx, const arrow::DoubleArray& chunk, int64_t i) {
                    data.float_data(idx) = chunk.Value(i);
                }, store_null);
        } else {
            ok = copyArrowChunks<arrow::FloatArray>(arr, *cd, xsink, "converting Arrow float column",
                [](ColumnData& data, int64_t idx, const arrow::FloatArray& chunk, int64_t i) {
                    data.float_data(idx) = chunk.Value(i);
                }, store_null);
        }
        if (!ok) {
            return nullptr;
        }
    } else if (arrow_type->id() == arrow::Type::STRING
            || arrow_type->id() == arrow::Type::LARGE_STRING) {
        cd->type = ColumnType::STRING;
        cd->str_data.resize(n);
        auto store_null = [](ColumnData&, int64_t) {};
        bool ok = true;
        if (arrow_type->id() == arrow::Type::STRING) {
            ok = copyArrowChunks<arrow::StringArray>(arr, *cd, xsink, "converting Arrow string column",
                [](ColumnData& data, int64_t idx, const arrow::StringArray& chunk, int64_t i) {
                    data.str_data[idx] = chunk.GetString(i);
                }, store_null);
        } else {
            ok = copyArrowChunks<arrow::LargeStringArray>(arr, *cd, xsink, "converting Arrow large string column",
                [](ColumnData& data, int64_t idx, const arrow::LargeStringArray& chunk, int64_t i) {
                    data.str_data[idx] = chunk.GetString(i);
                }, store_null);
        }
        if (!ok) {
            return nullptr;
        }
    } else if (arrow_type->id() == arrow::Type::BOOL) {
        cd->type = ColumnType::BOOL;
        cd->bool_data.resize(n);
        if (!copyArrowChunks<arrow::BooleanArray>(arr, *cd, xsink, "converting Arrow boolean column",
                [](ColumnData& data, int64_t idx, const arrow::BooleanArray& chunk, int64_t i) {
                    data.bool_data[idx] = chunk.Value(i) ? 1 : 0;
                }, [](ColumnData& data, int64_t idx) { data.bool_data[idx] = 0; })) {
            return nullptr;
        }
    } else if (arrow_type->id() == arrow::Type::TIMESTAMP) {
        cd->type = ColumnType::DATE;
        cd->date_data.resize(n);
        auto ts_type = std::static_pointer_cast<arrow::TimestampType>(arrow_type);
        // a timestamp in seconds or milliseconds can be outside the range of a date cell, an int64 of microseconds
        // since the epoch; the first one is reported
        bool out_of_range = false;
        int64_t out_of_range_value = 0;
        if (!copyArrowChunks<arrow::TimestampArray>(arr, *cd, xsink, "converting Arrow timestamp column",
                [ts_type, &out_of_range, &out_of_range_value](ColumnData& data, int64_t idx,
                        const arrow::TimestampArray& chunk, int64_t i) {
                    int64_t val = chunk.Value(i);
                    bool overflow = false;
                    switch (ts_type->unit()) {
                        case arrow::TimeUnit::SECOND: overflow = __builtin_mul_overflow(val, 1000000, &val); break;
                        case arrow::TimeUnit::MILLI:  overflow = __builtin_mul_overflow(val, 1000, &val); break;
                        case arrow::TimeUnit::MICRO:  break;
                        // rounded down to the microsecond, as an export rounds a date down to the time unit
                        // (qore#6102)
                        case arrow::TimeUnit::NANO:   val = floorDiv(val, 1000); break;
                    }
                    if (overflow && !out_of_range) {
                        out_of_range = true;
                        out_of_range_value = chunk.Value(i);
                    }
                    data.date_data[idx] = val;
                }, [](ColumnData& data, int64_t idx) { data.date_data[idx] = 0; })) {
            return nullptr;
        }
        if (out_of_range) {
            QoreStringMaker desc("the timestamp " QLLD " %s after the epoch", (int64)out_of_range_value,
                ts_type->unit() == arrow::TimeUnit::SECOND ? "seconds" : "milliseconds");
            dataFrameRaiseDateRangeError(desc.c_str(), xsink);
            return nullptr;
        }
    } else {
        cd->type = ColumnType::AUTO;
        cd->auto_data.resize(n);
        int64_t idx = 0;
        for (int c = 0; c < arr->num_chunks(); ++c) {
            auto chunk = arr->chunk(c);
            for (int64_t i = 0; i < chunk->length(); ++i) {
                if (checkParquetCancel(idx, "converting Arrow complex column", xsink)) {
                    return nullptr;
                }
                if (chunk->IsNull(i)) {
                    cd->null_mask[idx] = 1;
                } else {
                    ValueHolder value(arrowScalarToQore(chunk, i, xsink), xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    cd->setAutoValue(idx, *value, xsink);
                }
                ++idx;
            }
        }
    }

    setArrowColumnarSchema(*cd, field, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (arrowTypeIsNestedOrDictionary(arr->type())) {
        cd->setExternalColumnRef(ExternalColumnKind::ARROW_CHUNKED_ARRAY,
            std::shared_ptr<void>(arr, static_cast<void*>(arr.get())));
    }
    return cd;
}

static std::shared_ptr<arrow::Array> denseBufferToArrowArray(const ColumnData& cd,
        const std::shared_ptr<arrow::DataType>& type, const std::string& column_name, ExceptionSink* xsink) {
    if (!cd.hasDenseBuffer() || cd.n_rows < 0 || cd.dense_buffer->size() != static_cast<size_t>(cd.n_rows)) {
        return nullptr;
    }

    QoreBufferElementType expected = arrowTypeToDenseBufferElementType(type);
    QoreBufferElementType actual = cd.dense_buffer_type;
    if (expected == QoreBufferElementType::Invalid || actual != expected
            || actual == QoreBufferElementType::String) {
        return nullptr;
    }
    if (actual == QoreBufferElementType::Decimal128) {
        if (type->id() != arrow::Type::DECIMAL128) {
            return nullptr;
        }
        auto decimal_type = std::static_pointer_cast<arrow::Decimal128Type>(type);
        if (cd.dense_buffer->getDecimalPrecision() != decimal_type->precision()
                || cd.dense_buffer->getDecimalScale() != decimal_type->scale()) {
            return nullptr;
        }
    } else if (actual == QoreBufferElementType::Int64 && type->id() != arrow::Type::INT64
            && !arrowTypeUsesMicrosecondInt64Buffer(type)) {
        return nullptr;
    }

    if (cd.dense_buffer->ensureHostStorage(xsink)) {
        return nullptr;
    }
    if (*xsink) {
        return nullptr;
    }

    const uint8_t* raw_data = static_cast<const uint8_t*>(cd.dense_buffer->getRawData());
    if (cd.n_rows && !raw_data) {
        return nullptr;
    }

    int64_t offset = 0;
    size_t data_size = 0;
    if (actual == QoreBufferElementType::Bool) {
        offset = static_cast<int64_t>(cd.dense_buffer->getRawDataBitOffset());
        data_size = qoreDataFrameBitmapBytes(cd.n_rows, static_cast<size_t>(offset));
    } else {
        size_t element_size = qore_buffer_element_storage_size(actual);
        if (static_cast<uint64_t>(cd.n_rows)
                > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) / element_size) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "DataFrame column '%s' is too large for zero-copy Arrow export",
                column_name.c_str());
            return nullptr;
        }
        data_size = static_cast<size_t>(cd.n_rows) * element_size;
    }

    int64_t null_count = 0;
    std::shared_ptr<arrow::Buffer> validity_buffer;
    auto owner = refQoreBufferOwner(cd.dense_buffer);
    if (cd.dense_buffer->hasNullableElements()) {
        size_t valid_count = cd.dense_buffer->countValid(xsink);
        if (*xsink) {
            return nullptr;
        }
        null_count = cd.n_rows - static_cast<int64_t>(valid_count);
        if (null_count > 0) {
            size_t validity_bit_offset = cd.dense_buffer->getRawValidityBitOffset();
            if (actual != QoreBufferElementType::Bool && validity_bit_offset) {
                return nullptr;
            }
            if (actual == QoreBufferElementType::Bool
                    && validity_bit_offset != static_cast<size_t>(offset)) {
                return nullptr;
            }
            const uint8_t* validity = cd.dense_buffer->getRawValidityData();
            if (!validity) {
                return nullptr;
            }
            size_t validity_size = qoreDataFrameBitmapBytes(cd.n_rows, validity_bit_offset);
            if (actual != QoreBufferElementType::Bool && validity_bit_offset) {
                validity_buffer = copyBitmapRangeToArrowBuffer(validity, validity_bit_offset, cd.n_rows, 0,
                    xsink, "realigning DataFrame validity bitmap for Arrow export");
            } else if (actual == QoreBufferElementType::Bool && validity_bit_offset != static_cast<size_t>(offset)) {
                validity_buffer = copyBitmapRangeToArrowBuffer(validity, validity_bit_offset, cd.n_rows,
                    static_cast<size_t>(offset), xsink,
                    "realigning DataFrame boolean validity bitmap for Arrow export");
            } else {
                validity_buffer = wrapQoreBufferMemory(validity, static_cast<int64_t>(validity_size), owner);
            }
            if (*xsink) {
                return nullptr;
            }
        }
    }

    auto data_buffer = wrapQoreBufferMemory(raw_data, static_cast<int64_t>(data_size), owner);
    std::vector<std::shared_ptr<arrow::Buffer>> buffers = {validity_buffer, data_buffer};
    auto data = arrow::ArrayData::Make(type, cd.n_rows, std::move(buffers), null_count, offset);
    return arrow::MakeArray(data);
}

static std::shared_ptr<arrow::Array> columnDataToArrowArray(const ColumnData& cd,
        const std::shared_ptr<arrow::DataType>& type, arrow::MemoryPool* pool, const std::string& column_name,
        ExceptionSink* xsink) {
    auto dense_arr = denseBufferToArrowArray(cd, type, column_name, xsink);
    if (*xsink || dense_arr) {
        return dense_arr;
    }

    auto builder_result = arrow::MakeBuilder(type, pool);
    if (!builder_result.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot create Arrow builder for column '%s' type '%s': %s",
            column_name.c_str(), type->ToString().c_str(), builder_result.status().ToString().c_str());
        return nullptr;
    }
    auto builder = std::move(builder_result).ValueUnsafe();
    if (checkArrowColumnStatus(builder->Reserve(cd.n_rows), xsink,
            "error reserving Arrow array", column_name)) {
        return nullptr;
    }

    for (int64_t i = 0; i < cd.n_rows; ++i) {
        if (checkParquetCancel(i, "building Arrow array from DataFrame column", xsink)) {
            return nullptr;
        }
        ValueHolder value(cd.isNull(i) ? QoreValue() : cd.getValueAt(i, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (!appendToArrowBuilder(builder.get(), type, *value, xsink)) {
            return nullptr;
        }
    }

    std::shared_ptr<arrow::Array> arr;
    auto status = builder->Finish(&arr);
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error building Arrow array for column '%s': %s",
            column_name.c_str(), status.ToString().c_str());
        return nullptr;
    }
    return arr;
}

static std::shared_ptr<arrow::Table> dataFrameToArrowTable(const std::vector<Column>& columns,
        int64_t n_rows, arrow::MemoryPool* pool, ExceptionSink* xsink) {
    std::vector<std::shared_ptr<arrow::Field>> fields;
    std::vector<std::shared_ptr<arrow::ChunkedArray>> arrays;

    size_t column_index = 0;
    for (const auto& col : columns) {
        if (column_index && !(column_index % 100)
                && qore_check_cancel(xsink, "building Arrow table from DataFrame columns")) {
            return nullptr;
        }
        ++column_index;
        // a column name is in the default encoding, and an Arrow name in UTF-8
        std::string arrow_name = arrowName(col.name, xsink);
        if (*xsink) {
            return nullptr;
        }

        const ColumnData& cd = *col.data;
        if (cd.has_columnar_schema) {
            QoreColumnarTypeDescriptor schema = cd.columnar_schema;
            schema.name = col.name;
            schema.nullable = schema.nullable || cd.countNull() > 0;
            auto field = columnarDescriptorToArrowField(schema, col.name, xsink);
            if (!field) {
                return nullptr;
            }
            if (cd.external_column_kind == ExternalColumnKind::ARROW_CHUNKED_ARRAY
                    && cd.external_column_owner) {
                auto chunked = std::static_pointer_cast<arrow::ChunkedArray>(cd.external_column_owner);
                if (chunked->length() == cd.n_rows && chunked->type()->Equals(field->type())) {
                    fields.push_back(field);
                    arrays.push_back(chunked);
                    continue;
                }
            }
            auto arr = columnDataToArrowArray(cd, field->type(), pool, col.name, xsink);
            if (!arr) {
                return nullptr;
            }
            fields.push_back(field);
            arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
            continue;
        }

        switch (cd.type) {
            case ColumnType::INT64: {
                auto type = arrow::int64();
                fields.push_back(arrow::field(arrow_name, type));
                auto dense_arr = denseBufferToArrowArray(cd, type, col.name, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (dense_arr) {
                    arrays.push_back(std::make_shared<arrow::ChunkedArray>(dense_arr));
                    break;
                }
                arrow::Int64Builder builder(pool);
                if (checkArrowColumnStatus(builder.Reserve(cd.n_rows), xsink,
                        "error reserving Arrow int64 array", col.name)) {
                    return nullptr;
                }
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "building Arrow int64 array", xsink)) {
                        return nullptr;
                    }
                    auto st = cd.isNull(i) ? builder.AppendNull() : builder.Append(cd.int_data[i]);
                    if (checkArrowColumnStatus(st, xsink, "error appending Arrow int64 value", col.name)) {
                        return nullptr;
                    }
                }
                std::shared_ptr<arrow::Array> arr;
                auto st = builder.Finish(&arr);
                if (!st.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "error building Arrow int64 array for column '%s': %s",
                        col.name.c_str(), st.ToString().c_str());
                    return nullptr;
                }
                arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
                break;
            }
            case ColumnType::FLOAT64: {
                auto type = arrow::float64();
                fields.push_back(arrow::field(arrow_name, type));
                auto dense_arr = denseBufferToArrowArray(cd, type, col.name, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (dense_arr) {
                    arrays.push_back(std::make_shared<arrow::ChunkedArray>(dense_arr));
                    break;
                }
                arrow::DoubleBuilder builder(pool);
                if (checkArrowColumnStatus(builder.Reserve(cd.n_rows), xsink,
                        "error reserving Arrow float64 array", col.name)) {
                    return nullptr;
                }
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "building Arrow float64 array", xsink)) {
                        return nullptr;
                    }
                    auto st = cd.isNull(i) ? builder.AppendNull() : builder.Append(cd.float_data(i));
                    if (checkArrowColumnStatus(st, xsink, "error appending Arrow float64 value", col.name)) {
                        return nullptr;
                    }
                }
                std::shared_ptr<arrow::Array> arr;
                auto st = builder.Finish(&arr);
                if (!st.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "error building Arrow float64 array for column '%s': %s",
                        col.name.c_str(), st.ToString().c_str());
                    return nullptr;
                }
                arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
                break;
            }
            case ColumnType::STRING: {
                fields.push_back(arrow::field(arrow_name, arrow::utf8()));
                arrow::StringBuilder builder(pool);
                if (checkArrowColumnStatus(builder.Reserve(cd.n_rows), xsink,
                        "error reserving Arrow string array", col.name)) {
                    return nullptr;
                }
                int64_t data_bytes = 0;
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "sizing Arrow string array", xsink)) {
                        return nullptr;
                    }
                    if (cd.isNull(i)) {
                        continue;
                    }
                    if (static_cast<uint64_t>(cd.str_data[i].size())
                            > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) - data_bytes) {
                        xsink->raiseException("DATAFRAME-IO-ERROR",
                            "DataFrame string column '%s' is too large for Arrow export",
                            col.name.c_str());
                        return nullptr;
                    }
                    data_bytes += static_cast<int64_t>(cd.str_data[i].size());
                }
                if (checkArrowColumnStatus(builder.ReserveData(data_bytes), xsink,
                        "error reserving Arrow string data", col.name)) {
                    return nullptr;
                }
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "building Arrow string array", xsink)) {
                        return nullptr;
                    }
                    auto st = cd.isNull(i) ? builder.AppendNull() : builder.Append(cd.str_data[i]);
                    if (checkArrowColumnStatus(st, xsink, "error appending Arrow string value", col.name)) {
                        return nullptr;
                    }
                }
                std::shared_ptr<arrow::Array> arr;
                auto st = builder.Finish(&arr);
                if (!st.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "error building Arrow string array for column '%s': %s",
                        col.name.c_str(), st.ToString().c_str());
                    return nullptr;
                }
                arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
                break;
            }
            case ColumnType::BOOL: {
                auto type = arrow::boolean();
                fields.push_back(arrow::field(arrow_name, type));
                auto dense_arr = denseBufferToArrowArray(cd, type, col.name, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (dense_arr) {
                    arrays.push_back(std::make_shared<arrow::ChunkedArray>(dense_arr));
                    break;
                }
                arrow::BooleanBuilder builder(pool);
                if (checkArrowColumnStatus(builder.Reserve(cd.n_rows), xsink,
                        "error reserving Arrow boolean array", col.name)) {
                    return nullptr;
                }
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "building Arrow boolean array", xsink)) {
                        return nullptr;
                    }
                    auto st = cd.isNull(i) ? builder.AppendNull() : builder.Append(cd.bool_data[i] != 0);
                    if (checkArrowColumnStatus(st, xsink, "error appending Arrow boolean value", col.name)) {
                        return nullptr;
                    }
                }
                std::shared_ptr<arrow::Array> arr;
                auto st = builder.Finish(&arr);
                if (!st.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "error building Arrow boolean array for column '%s': %s",
                        col.name.c_str(), st.ToString().c_str());
                    return nullptr;
                }
                arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
                break;
            }
            case ColumnType::DATE: {
                auto ts_type = arrow::timestamp(arrow::TimeUnit::MICRO, "UTC");
                fields.push_back(arrow::field(arrow_name, ts_type));
                auto dense_arr = denseBufferToArrowArray(cd, ts_type, col.name, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (dense_arr) {
                    arrays.push_back(std::make_shared<arrow::ChunkedArray>(dense_arr));
                    break;
                }
                arrow::TimestampBuilder builder(ts_type, pool);
                if (checkArrowColumnStatus(builder.Reserve(cd.n_rows), xsink,
                        "error reserving Arrow timestamp array", col.name)) {
                    return nullptr;
                }
                for (int64_t i = 0; i < cd.n_rows; ++i) {
                    if (checkParquetCancel(i, "building Arrow timestamp array", xsink)) {
                        return nullptr;
                    }
                    auto st = cd.isNull(i) ? builder.AppendNull() : builder.Append(cd.date_data[i]);
                    if (checkArrowColumnStatus(st, xsink, "error appending Arrow timestamp value", col.name)) {
                        return nullptr;
                    }
                }
                std::shared_ptr<arrow::Array> arr;
                auto st = builder.Finish(&arr);
                if (!st.ok()) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "error building Arrow timestamp array for column '%s': %s",
                        col.name.c_str(), st.ToString().c_str());
                    return nullptr;
                }
                arrays.push_back(std::make_shared<arrow::ChunkedArray>(arr));
                break;
            }
            case ColumnType::AUTO: {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "DataFrame column '%s' has type 'auto' and no Arrow schema metadata; construct it from "
                    "ColumnarResult with schema metadata or convert the column explicitly before Arrow export",
                    col.name.c_str());
                return nullptr;
            }
            default:
                break;
        }
    }

    return arrow::Table::Make(arrow::schema(fields), arrays, n_rows);
}

QoreDataFrame* QoreDataFrame::readParquet(const std::string& path,
        const QoreHashNode* options, ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "reading Parquet file")) {
        return nullptr;
    }
    arrow::MemoryPool* pool = qoreArrowMemoryPool();
    QoreParquetReadOptions read_options;
    if (!qoreParquetReadOptions(options, read_options, xsink)) {
        return nullptr;
    }

    // the file is read on behalf of the calling program, so its sandbox must allow it
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_READ, xsink)) {
        return nullptr;
    }

    // Open file with O_CLOEXEC and move off standard descriptors 0-2 before handing fd to Arrow (qore#8639)
    int fd = openParquetReadFd(path, xsink);
    if (fd < 0) {
        return nullptr;
    }
    auto maybe_infile = arrow::io::ReadableFile::Open(fd, pool);
    if (!maybe_infile.ok()) {
#ifdef _WIN32
        ::_close(fd);
#else
        ::close(fd);
#endif
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open Parquet file '%s': %s", path.c_str(),
            maybe_infile.status().ToString().c_str());
        return nullptr;
    }
    auto infile = maybe_infile.ValueOrDie();

    // Open Parquet reader via FileReaderBuilder; the Parquet file reader (pages, decompression, page indexes) gets
    // the same memory pool as the Arrow reader (issues #6171 and #6210)
    std::unique_ptr<parquet::arrow::FileReader> reader;
    auto st_builder = parquet::arrow::FileReaderBuilder();
    st_builder.memory_pool(pool);
    auto status = st_builder.Open(infile, parquet::ReaderProperties(pool));
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open Parquet reader for '%s': %s", path.c_str(),
            status.ToString().c_str());
        return nullptr;
    }
    status = st_builder.Build(&reader);
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot build Parquet reader for '%s': %s", path.c_str(),
            status.ToString().c_str());
        return nullptr;
    }
    if (read_options.has_use_threads) {
        reader->set_use_threads(read_options.use_threads);
    }
    if (read_options.has_batch_size) {
        reader->set_batch_size(read_options.batch_size);
    }

    for (size_t i = 0; i < read_options.row_groups.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "validating Parquet row groups")) {
            return nullptr;
        }
        if (read_options.row_groups[i] >= reader->num_row_groups()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "Parquet row group %d is out of range; file has %d row groups",
                read_options.row_groups[i], reader->num_row_groups());
            return nullptr;
        }
    }

    std::vector<std::string> read_columns;
    bool has_read_columns = read_options.has_columns;
    if (read_options.has_columns) {
        read_columns = read_options.arrow_columns;
        if (read_options.has_filters) {
            qoreParquetAppendFilterColumns(read_columns, read_options.filters, xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    std::vector<int> row_groups_to_read;
    bool read_by_row_group = read_options.has_row_groups
        || (read_options.has_filters && read_options.use_statistics);
    if (read_by_row_group) {
        row_groups_to_read = qoreParquetFilteredRowGroups(reader, read_options, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    // Read requested data into an Arrow Table.  When filters refer to
    // non-projected columns, those columns are decoded for exact filtering and
    // removed from the final DataFrame below.
    std::shared_ptr<arrow::Table> table;
    std::vector<int> column_indices;
    if (has_read_columns) {
        column_indices = qoreParquetColumnIndicesForNames(reader, read_columns, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    // Apache Arrow <= 19.0.0 (for example 18.1.0) fails when no row group is read
    // because parquet::arrow::LeafReader::LoadBatch() unconditionally fetches
    // column_chunk_metadata() for row_group_index_, which starts at -1 until a
    // chunk is loaded (Arrow 19.0.1+ only fetches it when num_target_row_groups == 1;
    // qore#8500).  Build an empty table directly from the reader's schema whenever
    // no row groups are selected (or the file has 0 row groups); column projection
    // and reordering still run below.
    if ((read_by_row_group && row_groups_to_read.empty()) || reader->num_row_groups() == 0) {
        std::shared_ptr<arrow::Schema> schema;
        if (has_read_columns && read_columns.empty()) {
            // qoreParquetReorderTopLevelColumns() returns the table unchanged when
            // names is empty, so passing the full schema would return all columns
            // instead of 0 columns for an explicit columns: () projection.
            schema = arrow::schema({});
            status = arrow::Status::OK();
        } else {
            status = reader->GetSchema(&schema);
        }
        if (status.ok()) {
            if (!schema) {
                status = arrow::Status::IOError("Parquet reader returned null schema");
            } else {
                auto empty_result = arrow::Table::MakeEmpty(schema, pool);
                status = empty_result.status();
                if (empty_result.ok()) {
                    table = std::move(empty_result).ValueOrDie();
                }
            }
        }
    } else {
#if PARQUET_VERSION_MAJOR >= 24
        // Arrow 24 replaced the output-parameter overloads with Result-returning
        // reads.  Keep the older API below for distribution SDKs predating it.
        auto table_result = [&]() -> arrow::Result<std::shared_ptr<arrow::Table>> {
            if (read_by_row_group && has_read_columns) {
                return reader->ReadRowGroups(row_groups_to_read, column_indices);
            } else if (read_by_row_group) {
                return reader->ReadRowGroups(row_groups_to_read);
            } else if (has_read_columns) {
                return reader->ReadTable(column_indices);
            }
            return reader->ReadTable();
        }();
        status = table_result.status();
        if (table_result.ok()) {
            table = std::move(table_result).ValueOrDie();
        }
#else
        if (read_by_row_group && has_read_columns) {
            status = reader->ReadRowGroups(row_groups_to_read, column_indices, &table);
        } else if (read_by_row_group) {
            status = reader->ReadRowGroups(row_groups_to_read, &table);
        } else if (has_read_columns) {
            status = reader->ReadTable(column_indices, &table);
        } else {
            status = reader->ReadTable(&table);
        }
#endif
    }
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error reading Parquet table from '%s': %s", path.c_str(),
            status.ToString().c_str());
        return nullptr;
    }
    if (has_read_columns) {
        table = qoreParquetReorderTopLevelColumns(table, read_columns, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    // Convert Arrow Table to DataFrame
    auto* df = new QoreDataFrame();
    df->n_rows = table->num_rows();

    for (int c = 0; c < table->num_columns(); ++c) {
        if (c && !(c % 100) && qore_check_cancel(xsink, "converting Parquet table to DataFrame")) {
            delete df;
            return nullptr;
        }

        auto arrow_col = table->column(c);
        std::string col_name = qoreName(table->schema()->field(c)->name(), xsink);
        if (*xsink) {
            delete df;
            return nullptr;
        }

        auto cd = arrowColumnToDF(arrow_col, table->schema()->field(c), xsink);
        if (*xsink) {
            delete df;
            return nullptr;
        }

        Column col;
        col.name = col_name;
        col.data = std::move(cd);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    std::unique_ptr<QoreDataFrame> filtered(df);
    if (read_options.has_filters) {
        for (size_t i = 0; i < read_options.filters.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "applying Parquet filters")) {
                return nullptr;
            }
            const auto& filter = read_options.filters[i];
            filtered.reset(filtered->filter(filter.column, filter.op, filter.value, xsink));
            if (*xsink) {
                return nullptr;
            }
        }
    }

    if (read_options.has_filters && read_options.has_columns) {
        ReferenceHolder<QoreListNode> projection(qoreParquetBuildColumnList(read_options.columns, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        filtered.reset(filtered->select(*projection, xsink));
        if (*xsink) {
            return nullptr;
        }
    }

    return filtered.release();
}

QoreDataFrame* QoreDataFrame::fromArrowIpc(const BinaryNode* data,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "reading Arrow IPC data")) {
        return nullptr;
    }

    auto buffer = wrapBinaryAsArrowBuffer(data, xsink);
    if (*xsink) {
        return nullptr;
    }
    // the IPC readers allocate (for decompression, for example) from the same pool as the rest of the module (issues
    // #6171 and #6210)
    auto read_options = arrow::ipc::IpcReadOptions::Defaults();
    read_options.memory_pool = qoreArrowMemoryPool();
    auto stream_source = std::make_shared<arrow::io::BufferReader>(buffer);
    auto maybe_stream_reader = arrow::ipc::RecordBatchStreamReader::Open(stream_source, read_options);

    std::shared_ptr<arrow::Table> table;
    if (maybe_stream_reader.ok()) {
        auto maybe_table = maybe_stream_reader.ValueOrDie()->ToTable();
        if (!maybe_table.ok()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "error reading Arrow IPC stream: %s", maybe_table.status().ToString().c_str());
            return nullptr;
        }
        table = maybe_table.ValueOrDie();
    } else {
        auto file_source = std::make_shared<arrow::io::BufferReader>(buffer);
        auto maybe_file_reader = arrow::ipc::RecordBatchFileReader::Open(file_source, read_options);
        if (!maybe_file_reader.ok()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "cannot open Arrow IPC data as stream or file; stream error: %s; file error: %s",
                maybe_stream_reader.status().ToString().c_str(),
                maybe_file_reader.status().ToString().c_str());
            return nullptr;
        }
        auto maybe_table = maybe_file_reader.ValueOrDie()->ToTable();
        if (!maybe_table.ok()) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "error reading Arrow IPC file: %s", maybe_table.status().ToString().c_str());
            return nullptr;
        }
        table = maybe_table.ValueOrDie();
    }

    if (qore_check_cancel(xsink, "converting Arrow IPC data to DataFrame")) {
        return nullptr;
    }

    auto* df = new QoreDataFrame();
    df->n_rows = table->num_rows();

    for (int c = 0; c < table->num_columns(); ++c) {
        if (c && !(c % 100) && qore_check_cancel(xsink, "converting Arrow IPC table to DataFrame")) {
            delete df;
            return nullptr;
        }

        auto arrow_col = table->column(c);
        std::string col_name = qoreName(table->schema()->field(c)->name(), xsink);
        if (*xsink) {
            delete df;
            return nullptr;
        }

        auto cd = arrowColumnToDF(arrow_col, table->schema()->field(c), xsink);
        if (*xsink) {
            delete df;
            return nullptr;
        }

        Column col;
        col.name = col_name;
        col.data = std::move(cd);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

BinaryNode* QoreDataFrame::toArrowIpc(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "writing Arrow IPC data")) {
        return nullptr;
    }
    arrow::MemoryPool* pool = qoreArrowMemoryPool();

    std::shared_ptr<arrow::Table> table;
    {
        std::lock_guard<std::mutex> lk(mtx);
        table = dataFrameToArrowTable(columns, n_rows, pool, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    auto maybe_sink = arrow::io::BufferOutputStream::Create(4096, pool);
    if (!maybe_sink.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot create Arrow IPC output buffer: %s", maybe_sink.status().ToString().c_str());
        return nullptr;
    }
    auto sink = maybe_sink.ValueOrDie();

    auto write_options = arrow::ipc::IpcWriteOptions::Defaults();
    write_options.memory_pool = pool;
    auto maybe_writer = arrow::ipc::MakeStreamWriter(sink.get(), table->schema(), write_options);
    if (!maybe_writer.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot create Arrow IPC stream writer: %s", maybe_writer.status().ToString().c_str());
        return nullptr;
    }
    auto writer = maybe_writer.ValueOrDie();

    auto status = writer->WriteTable(*table);
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error writing Arrow IPC stream: %s", status.ToString().c_str());
        return nullptr;
    }

    status = writer->Close();
    if (!status.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error closing Arrow IPC stream writer: %s", status.ToString().c_str());
        return nullptr;
    }

    auto maybe_buffer = sink->Finish();
    if (!maybe_buffer.ok()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "error finalizing Arrow IPC output buffer: %s", maybe_buffer.status().ToString().c_str());
        return nullptr;
    }

    auto buffer = maybe_buffer.ValueOrDie();
    SimpleRefHolder<BinaryNode> out(new BinaryNode());
    if (buffer->size()) {
        out->append(buffer->data(), static_cast<size_t>(buffer->size()));
    }
    return out.release();
}

//! The Arrow output stream of writeParquet(): writes to the descriptor of a DataFrameAtomicFile (qore#8532)
/** The stream does not own the descriptor, which the DataFrameAtomicFile syncs and closes before the rename.  It
    keeps the \c errno of a failed write, so that the error is raised with the text of the system
    (\c ENOSPC, \c EFBIG, \c EIO, ...), and its position, so that a target that cannot seek (a FIFO) can be written.
*/
class ParquetFdOutputStream : public arrow::io::OutputStream {
public:
    DLLLOCAL ParquetFdOutputStream(int fd) : fd(fd) {
    }

    DLLLOCAL arrow::Status Close() override {
        is_closed = true;
        return arrow::Status::OK();
    }

    DLLLOCAL bool closed() const override {
        return is_closed;
    }

    DLLLOCAL arrow::Result<int64_t> Tell() const override {
        if (is_closed) {
            return arrow::Status::Invalid("operation on a closed Parquet output file");
        }
        return pos;
    }

    DLLLOCAL arrow::Status Write(const void* data, int64_t nbytes) override {
        if (is_closed) {
            return arrow::Status::Invalid("operation on a closed Parquet output file");
        }
        if (write_err) {
            return arrow::Status::IOError(strerror(write_err));
        }
        const char* p = static_cast<const char*>(data);
        while (nbytes > 0) {
            ssize_t rc = ::write(fd, p, static_cast<size_t>(nbytes));
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                write_err = errno;
                return arrow::Status::IOError(strerror(write_err));
            }
            p += rc;
            nbytes -= rc;
            pos += rc;
        }
        return arrow::Status::OK();
    }

    using arrow::io::Writable::Write;

    //! Returns the errno of the first failed write, or 0
    DLLLOCAL int getWriteError() const {
        return write_err;
    }

private:
    //! the descriptor of the file, owned by the DataFrameAtomicFile
    int fd;
    //! the number of bytes written
    int64_t pos = 0;
    //! the errno of the first failed write
    int write_err = 0;
    //! true after Close()
    bool is_closed = false;
};

//! Raises the error of a step of the Parquet writer: the error of the system if a write failed, else the Arrow error
/** @return -1
*/
static int raiseParquetWriteError(const DataFrameAtomicFile& out, const ParquetFdOutputStream& stream,
        const arrow::Status& status, ExceptionSink* xsink) {
    if (stream.getWriteError()) {
        return out.raiseError(xsink, "error writing file '%s'", stream.getWriteError());
    }
    xsink->raiseException("DATAFRAME-IO-ERROR", "error writing Parquet file '%s': %s", out.getTarget().c_str(),
        status.ToString().c_str());
    return -1;
}

//! Writes a table to the file of writeParquet(), and checks every step: the schema, the write and the footer
/** @return 0 for success, -1 if an exception was raised; the file is then removed by the caller's DataFrameAtomicFile
*/
static int writeParquetTable(const arrow::Table& table, arrow::MemoryPool* pool, const DataFrameAtomicFile& out,
        int64_t row_group_size, std::shared_ptr<parquet::WriterProperties> properties,
        std::shared_ptr<parquet::ArrowWriterProperties> arrow_properties, ExceptionSink* xsink) {
    auto stream = std::make_shared<ParquetFdOutputStream>(out.getFd());

    // Arrow and Parquet report their errors as a Status; a C++ exception that one of them throws is raised too
    try {
        // the schema is converted to a Parquet schema here, and a type that Parquet cannot write fails here
        auto maybe_writer = parquet::arrow::FileWriter::Open(*table.schema(), pool, stream, std::move(properties),
            std::move(arrow_properties));
        if (!maybe_writer.ok()) {
            return raiseParquetWriteError(out, *stream, maybe_writer.status(), xsink);
        }
        std::unique_ptr<parquet::arrow::FileWriter> writer = maybe_writer.MoveValueUnsafe();

        arrow::Status status = writer->WriteTable(table, row_group_size);
        if (!status.ok()) {
            return raiseParquetWriteError(out, *stream, status, xsink);
        }
        // writes the footer
        status = writer->Close();
        if (!status.ok()) {
            return raiseParquetWriteError(out, *stream, status, xsink);
        }
        // the stream is unbuffered: its data was written by the writes above, whose errors were checked
        status = stream->Close();
        if (!status.ok()) {
            return raiseParquetWriteError(out, *stream, status, xsink);
        }
    } catch (const std::exception& e) {
        xsink->raiseException("DATAFRAME-IO-ERROR", "error writing Parquet file '%s': %s", out.getTarget().c_str(),
            e.what());
        return -1;
    }
    return 0;
}

void QoreDataFrame::writeParquet(const std::string& path, const QoreHashNode* options,
        ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "writing Parquet file")) {
        return;
    }
    arrow::MemoryPool* pool = qoreArrowMemoryPool();
    QoreParquetWriteOptions write_options;
    if (!qoreParquetWriteOptions(options, write_options, xsink)) {
        return;
    }

    // the file is written on behalf of the calling program, so its sandbox must allow it; this is checked before the
    // data is converted
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }

    std::lock_guard<std::mutex> lk(mtx);

    auto table = dataFrameToArrowTable(columns, n_rows, pool, xsink);
    if (*xsink) {
        return;
    }

    parquet::WriterProperties::Builder properties_builder;
    // the column writers allocate from the pool of the writer properties (issues #6171 and #6210)
    properties_builder.memory_pool(pool);
    if (write_options.has_compression) {
        properties_builder.compression(write_options.compression);
    }
    if (write_options.has_use_dictionary) {
        if (write_options.use_dictionary) {
            properties_builder.enable_dictionary();
        } else {
            properties_builder.disable_dictionary();
        }
    }
    if (write_options.has_write_statistics) {
        if (write_options.write_statistics) {
            properties_builder.enable_statistics();
        } else {
            properties_builder.disable_statistics();
        }
    }
    if (write_options.has_write_page_index) {
        if (write_options.write_page_index) {
            properties_builder.enable_write_page_index();
        } else {
            properties_builder.disable_write_page_index();
        }
    }

    parquet::ArrowWriterProperties::Builder arrow_properties_builder;
    if (write_options.has_use_threads) {
        arrow_properties_builder.set_use_threads(write_options.use_threads);
    }
    if (write_options.store_schema) {
        // the writer serializes the schema in Arrow's default pool, which is the module's pool
        arrow_properties_builder.store_schema();
    }

    int64_t row_group_size = write_options.has_row_group_size
        ? write_options.row_group_size
        : (table->num_rows() > 0 ? table->num_rows() : 1024);

    // the file is written to a temporary file that replaces the target only when it was written completely, so that
    // the target is left unchanged by any error (qore#8532)
    DataFrameAtomicFile out(".dataframe-parquet-tmp-");
    if (out.open(path, xsink)) {
        return;
    }
    if (writeParquetTable(*table, pool, out, row_group_size, properties_builder.build(),
            arrow_properties_builder.build(), xsink)) {
        return;
    }
    // the file is synced (unless the sync option is False) and closed, and it replaces the target
    out.commit(xsink, write_options.sync);
}

QoreHashNode* QoreDataFrame::getArrowMemoryPoolInfo(const QoreStringNode* backend, ExceptionSink* xsink) {
    arrow::MemoryPool* pool = nullptr;
    if (!backend) {
        pool = qoreArrowMemoryPool();
    } else {
        std::string name = dataFrameStdString(backend);
        std::vector<std::string> supported = arrow::SupportedMemoryBackendNames();
        arrow::Status status;
        if (std::find(supported.begin(), supported.end(), name) == supported.end()) {
            std::string names;
            for (const std::string& supported_name : supported) {
                if (!names.empty()) {
                    names += ", ";
                }
                names += supported_name;
            }
            xsink->raiseException("DATAFRAME-ERROR", "Arrow memory pool backend '%s' is not supported by this Arrow "
                "build; supported backends: %s", name.c_str(), names.c_str());
            return nullptr;
        }
        if (name == "system") {
            pool = arrow::system_memory_pool();
        } else if (name == "jemalloc") {
            status = arrow::jemalloc_memory_pool(&pool);
        } else if (name == "mimalloc") {
            status = arrow::mimalloc_memory_pool(&pool);
        } else {
            status = arrow::Status::NotImplemented("the dataframe module cannot get the pool of this backend");
        }
        if (!status.ok()) {
            xsink->raiseException("DATAFRAME-ERROR", "cannot get the Arrow memory pool of backend '%s': %s",
                name.c_str(), status.ToString().c_str());
            return nullptr;
        }
    }
    assert(pool);

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclArrowMemoryPoolInfo, xsink), xsink);
    h->setKeyValue("backend", new QoreStringNode(pool->backend_name()), xsink);
    h->setKeyValue("bytes_allocated", pool->bytes_allocated(), xsink);
    h->setKeyValue("max_memory", pool->max_memory(), xsink);
    h->setKeyValue("total_bytes_allocated", pool->total_bytes_allocated(), xsink);
    h->setKeyValue("num_allocations", pool->num_allocations(), xsink);
    return *xsink ? nullptr : h.release();
}

QoreListNode* QoreDataFrame::getArrowMemoryBackends() {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    for (const std::string& name : arrow::SupportedMemoryBackendNames()) {
        rv->push(new QoreStringNode(name), nullptr);
    }
    return rv.release();
}

QoreListNode* QoreDataFrame::getParquetCompressionCodecs() {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    rv->push(new QoreStringNode("none"), nullptr);
    if (qoreParquetCodecIsAvailable(parquet::Compression::SNAPPY)) {
        rv->push(new QoreStringNode("snappy"), nullptr);
    }
    if (qoreParquetCodecIsAvailable(parquet::Compression::GZIP)) {
        rv->push(new QoreStringNode("gzip"), nullptr);
    }
    if (qoreParquetCodecIsAvailable(parquet::Compression::BROTLI)) {
        rv->push(new QoreStringNode("brotli"), nullptr);
    }
    if (qoreParquetCodecIsAvailable(parquet::Compression::ZSTD)) {
        rv->push(new QoreStringNode("zstd"), nullptr);
    }
    if (qoreParquetCodecIsAvailable(parquet::Compression::LZ4)) {
        rv->push(new QoreStringNode("lz4"), nullptr);
        rv->push(new QoreStringNode("lz4_raw"), nullptr);
    }
    return rv.release();
}

#ifdef DEBUG
QoreValue f_dbg_parquet_set_disabled_codec(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreValue v = get_param_value(params, 0);
    if (v.isNullOrNothing()) {
        g_disabled_parquet_codec.store(-1, std::memory_order_release);
        return QoreValue();
    }
    std::string codec = qoreParquetStringValue(v);
    parquet::Compression::type parsed;
    if (!qoreParquetCompressionFromName(codec, parsed) || parsed == parquet::Compression::UNCOMPRESSED) {
        xsink->raiseException("DBG-ARGUMENT-ERROR",
            "dbg_parquet_set_disabled_codec(): invalid compressible codec '%s'", codec.c_str());
        return QoreValue();
    }
    g_disabled_parquet_codec.store(static_cast<int>(parsed), std::memory_order_release);
    return QoreValue();
}
#endif

} // namespace QoreDataFrameNS
