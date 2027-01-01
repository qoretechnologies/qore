/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_DataFrame.h

    DataFrame class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_DATAFRAME_QC_DATAFRAME_H
#define _QORE_DATAFRAME_QC_DATAFRAME_H

#include "df_column.h"

#include <qore/QoreColumnarResult.h>

#include <mutex>
#include <unordered_map>
#include <vector>

#include "qore/intern/qore_keyed_hash.h"

//! the index of the columns of a DataFrame by name, with the keyed hash of the process (qore#7750)
/** The hash tables of the module that are keyed by values use the keyed hash of the process, whose key the module's
    initialization creates, so that constructing them cannot fail
*/
typedef qore_keyed_string_map<size_t> df_col_index_t;

// Forward declarations for QPP
DLLEXPORT extern qore_classid_t CID_DATAFRAME;
DLLLOCAL extern QoreClass* QC_DATAFRAME;

DLLLOCAL void preinitDataFrameClass();
DLLLOCAL QoreClass* initDataFrameClass(QoreNamespace& ns);

DLLLOCAL extern const TypedHashDecl* hashdeclDataFrameShape;
DLLLOCAL extern const TypedHashDecl* hashdeclColumnStats;
DLLLOCAL extern const TypedHashDecl* hashdeclCsvOptions;
DLLLOCAL extern const TypedHashDecl* hashdeclParquetReadOptions;
DLLLOCAL extern const TypedHashDecl* hashdeclParquetWriteOptions;
DLLLOCAL extern const TypedHashDecl* hashdeclArrowMemoryPoolInfo;

namespace QoreDataFrameNS {

//! Columnar DataFrame with typed columns and null support
/** Thread-safe: concurrent read operations after construction are safe.
    Mutation operations (addColumn, dropColumn, renameColumn) are serialized.
    Query operations (select, filter, etc.) return new DataFrames.

    The DataFrame of an object reports the values of its columns that can be part of a cycle to the garbage
    collector (Pattern B in design/dgc.md); see attach().
*/
class QoreDataFrame : public AbstractScannablePrivateData {
public:
    //! Empty constructor
    DLLLOCAL QoreDataFrame();

    //! Releases the columns that the DataFrame reports to the garbage collector if destructor() was not called
    DLLLOCAL ~QoreDataFrame() override;

    // --- Garbage collection ---

    //! Called once, after the DataFrame has become the private data of the object
    /** From now on the DataFrame reports the values of its columns that need a scan to the garbage collector.  It
        must be the only one that reports them: a column whose values are reported by another DataFrame or
        GroupedDataFrame already is replaced by a copy (see claimScanColumns()).
    */
    DLLLOCAL void attach(QoreObject& self);

    //! Called by the object's destructor: releases the columns
    /** The DataFrame has no columns afterwards, so that private data that is still referenced after its object is
        gone holds no values that the collector cannot see.
    */
    DLLLOCAL void destructor(QoreObject& self, ExceptionSink* xsink);

    //! Reports the values of the columns that need a scan; see AbstractScannablePrivateData::scanValues()
    DLLLOCAL bool scanValues(QorePrivateDataScanner& scanner) override;

    //! Construct from a list of records (list<hash>)
    DLLLOCAL static QoreDataFrame* fromRecords(const QoreListNode* records,
        ExceptionSink* xsink);

    //! Construct from a hash of column lists (hash<auto> where each value is a list)
    DLLLOCAL static QoreDataFrame* fromColumns(const QoreHashNode* columns,
        ExceptionSink* xsink);

    //! Construct from a native ColumnarResult without materializing an intermediate hash
    DLLLOCAL static QoreDataFrame* fromColumnarResult(const QoreColumnarResult* result,
        ExceptionSink* xsink);

    // --- Metadata ---

    DLLLOCAL int64_t numRows() const;
    DLLLOCAL int64_t numCols() const;
    DLLLOCAL QoreListNode* columnNames(ExceptionSink* xsink) const;
    DLLLOCAL QoreListNode* dtypes(ExceptionSink* xsink) const;
    DLLLOCAL QoreHashNode* shape(ExceptionSink* xsink) const;

    // --- Column/Row Access ---

    //! Get a column's values as a Qore list
    DLLLOCAL QoreListNode* getColumn(const std::string& name, ExceptionSink* xsink) const;

    //! Get a column's values as a dense Qore buffer
    DLLLOCAL QoreBufferNode* getColumnBuffer(const std::string& name, ExceptionSink* xsink,
        bool* is_shared_storage = nullptr) const;

    //! Get a row as a hash
    DLLLOCAL QoreHashNode* getRow(int64_t index, ExceptionSink* xsink) const;

    //! Get the first n rows as a new DataFrame
    DLLLOCAL QoreDataFrame* head(int64_t n, ExceptionSink* xsink) const;

    //! Get the last n rows as a new DataFrame
    DLLLOCAL QoreDataFrame* tail(int64_t n, ExceptionSink* xsink) const;

    //! Get a slice [start, end) as a new DataFrame
    DLLLOCAL QoreDataFrame* slice(int64_t start, int64_t end, ExceptionSink* xsink) const;

    //! Get an inclusive row range as a new DataFrame
    DLLLOCAL QoreDataFrame* sliceRange(const QoreValue& start_index, const QoreValue& stop_index,
        ExceptionSink* xsink) const;

    // --- Conversion ---

    //! Convert to list<hash<auto>>
    DLLLOCAL QoreListNode* toRecords(ExceptionSink* xsink) const;

    //! Convert to hash of lists (column-oriented)
    DLLLOCAL QoreHashNode* toColumnHash(ExceptionSink* xsink) const;

    //! Convert to a columnar result, preserving dense buffers when available
    DLLLOCAL QoreColumnarResult* toColumnarResult(ExceptionSink* xsink) const;

    // --- Statistics ---

    //! Per-column descriptive statistics
    DLLLOCAL QoreListNode* describe(ExceptionSink* xsink) const;

    // --- Display ---

    //! String representation for display
    DLLLOCAL QoreStringNode* toString(int64_t max_rows, ExceptionSink* xsink) const;

    // --- CSV I/O ---

    //! Read a CSV file into a DataFrame
    DLLLOCAL static QoreDataFrame* readCSV(const std::string& path,
        const QoreHashNode* options, ExceptionSink* xsink);

    //! Write this DataFrame to a CSV file
    DLLLOCAL void writeCSV(const std::string& path, const QoreHashNode* options,
        ExceptionSink* xsink) const;

    // --- Query Operations (return new DataFrames) ---

    //! Select a subset of columns
    DLLLOCAL QoreDataFrame* select(const QoreListNode* columns, ExceptionSink* xsink) const;

    //! Filter rows by a single condition: column op value
    DLLLOCAL QoreDataFrame* filter(const std::string& column, const std::string& op,
        QoreValue value, ExceptionSink* xsink) const;

    //! Build a row mask with one byte per row by comparing one column with a value
    DLLLOCAL std::vector<uint8_t> compareColumnMask(const std::string& column, const std::string& op,
        QoreValue value, ExceptionSink* xsink) const;

    //! Filter rows using a row mask with one byte per row
    DLLLOCAL QoreDataFrame* filterMask(const std::vector<uint8_t>& mask, ExceptionSink* xsink) const;

    //! Build a new DataFrame from an arbitrary row index list
    DLLLOCAL QoreDataFrame* selectRows(const std::vector<int64_t>& indices,
        ExceptionSink* xsink) const;

    //! Sort by one or more columns
    DLLLOCAL QoreDataFrame* sortBy(const QoreListNode* columns,
        const QoreListNode* ascending, ExceptionSink* xsink) const;

    //! Concatenate DataFrames vertically (axis=0) or horizontally (axis=1)
    DLLLOCAL static QoreDataFrame* concat(const QoreListNode* dataframes, int axis,
        ExceptionSink* xsink);

    //! Fill null values with a constant
    DLLLOCAL QoreDataFrame* fillna(QoreValue value, ExceptionSink* xsink) const;

    //! Drop rows containing any null values
    DLLLOCAL QoreDataFrame* dropna(ExceptionSink* xsink) const;

    //! Count distinct values in one column
    DLLLOCAL QoreDataFrame* valueCounts(const std::string& column, bool dropna,
        bool sort_desc, const std::string& count_name, ExceptionSink* xsink) const;

    //! Return true if one column has a missing value
    DLLLOCAL bool hasMissingValue(const std::string& column, ExceptionSink* xsink) const;

    //! Return the number of distinct values in one column
    DLLLOCAL int64_t nunique(const std::string& column, bool dropna,
        ExceptionSink* xsink) const;

    //! Return a new DataFrame with an additional or replaced column
    DLLLOCAL QoreDataFrame* withColumn(const std::string& name,
        const QoreListNode* data, ExceptionSink* xsink) const;

    //! Pivot: long to wide format
    DLLLOCAL QoreDataFrame* pivot(const std::string& index_col,
        const std::string& columns_col, const std::string& values_col,
        const std::string& agg_func, ExceptionSink* xsink) const;

    //! Melt: wide to long format (unpivot)
    DLLLOCAL QoreDataFrame* melt(const QoreListNode* id_vars,
        const QoreListNode* value_vars, const std::string& var_name,
        const std::string& value_name, ExceptionSink* xsink) const;

    //! Row number within optional partition/order (window function)
    DLLLOCAL QoreListNode* rowNumber(const QoreHashNode* spec,
        ExceptionSink* xsink) const;

    //! Lag: access previous row's value (window function)
    DLLLOCAL QoreListNode* lag(const std::string& column, int64_t offset,
        const QoreHashNode* spec, ExceptionSink* xsink) const;

    //! Lead: access next row's value (window function)
    DLLLOCAL QoreListNode* lead(const std::string& column, int64_t offset,
        const QoreHashNode* spec, ExceptionSink* xsink) const;

    //! Cumulative sum (window function)
    DLLLOCAL QoreListNode* cumSum(const std::string& column,
        const QoreHashNode* spec, ExceptionSink* xsink) const;

    //! Rolling mean (window function)
    DLLLOCAL QoreListNode* rollingMean(const std::string& column,
        int64_t window_size, const QoreHashNode* spec, ExceptionSink* xsink) const;

    //! Join with another DataFrame
    /** @param other the right-side DataFrame
        @param on_columns join key column names (must exist in both DataFrames)
        @param how join type: "inner", "left", "right", "outer", "cross"
        @param xsink exception sink
        @return new DataFrame with joined rows
    */
    DLLLOCAL QoreDataFrame* join(const QoreDataFrame* other,
        const QoreListNode* on_columns, const std::string& how,
        ExceptionSink* xsink) const;

    // --- Parquet I/O via Apache Arrow and Parquet ---

    //! Read a Parquet file into a DataFrame
    DLLLOCAL static QoreDataFrame* readParquet(const std::string& path,
        const QoreHashNode* options, ExceptionSink* xsink);

    //! Write this DataFrame to a Parquet file
    DLLLOCAL void writeParquet(const std::string& path, const QoreHashNode* options,
        ExceptionSink* xsink) const;

    //! Read Arrow IPC stream or file data into a DataFrame
    DLLLOCAL static QoreDataFrame* fromArrowIpc(const BinaryNode* data,
        ExceptionSink* xsink);

    //! Write this DataFrame to an Arrow IPC stream binary
    DLLLOCAL BinaryNode* toArrowIpc(ExceptionSink* xsink) const;

    //! Returns the statistics of Arrow's default memory pool, or of the pool of the backend given
    /** the module allocates every Arrow and Parquet buffer from Arrow's default memory pool
    */
    DLLLOCAL static QoreHashNode* getArrowMemoryPoolInfo(const QoreStringNode* backend, ExceptionSink* xsink);

    //! Returns the names of the memory pool backends of the Arrow library
    DLLLOCAL static QoreListNode* getArrowMemoryBackends();

    //! Returns the canonical names of the Parquet compression codecs supported by the linked Arrow library
    DLLLOCAL static QoreListNode* getParquetCompressionCodecs();

    // --- ML Integration ---

    //! Extract numeric columns as a matrix (list of row lists)
    DLLLOCAL QoreListNode* toMatrix(const QoreListNode* columns,
        ExceptionSink* xsink) const;

    //! Extract a single numeric column as a flat list
    DLLLOCAL QoreListNode* toVector(const std::string& column,
        ExceptionSink* xsink) const;

    //! Create a DataFrame from a matrix (list of row lists) + column names
    DLLLOCAL static QoreDataFrame* fromMatrix(const QoreListNode* matrix,
        const QoreListNode* column_names, ExceptionSink* xsink);

    //! Access to internal columns for GroupedDataFrame (friend access)
    DLLLOCAL const std::vector<Column>& getColumns() const { return columns; }
    DLLLOCAL const df_col_index_t& getColIndex() const {
        return col_index;
    }
    DLLLOCAL int64_t getNumRows() const { return n_rows; }
    DLLLOCAL std::mutex& getMutex() const { return mtx; }

    // --- Mutation (in-place, under lock) ---

    //! @param self the object of the DataFrame
    DLLLOCAL void addColumn(QoreObject& self, const std::string& name, const QoreListNode* data,
        ExceptionSink* xsink);
    //! @param self the object of the DataFrame
    DLLLOCAL void dropColumn(QoreObject& self, const std::string& name, ExceptionSink* xsink);
    DLLLOCAL void renameColumn(const std::string& old_name,
        const std::string& new_name, ExceptionSink* xsink);

private:
    friend class QoreGroupedDataFrame;

    std::vector<Column> columns;
    df_col_index_t col_index;
    int64_t n_rows = 0;
    mutable std::mutex mtx;

    //! Held while columns, attached and scan_columns are changed, and by the garbage collector's scan
    /** A leaf lock, taken after mtx: no value is released and no Qore code runs while it is held, so the scan, which
        only tries it, never finds it held by its own thread.
    */
    mutable std::mutex scan_mtx;
    //! True from attach() until destructor(): the DataFrame reports its values to the collector
    bool attached = false;
    //! The number of columns whose values the DataFrame reports while attached
    size_t scan_columns = 0;
    //! Weak (tRef) QoreObject owner registered on dense column buffers' storage roots (qore#9576)
    const QoreObject* owner_obj = nullptr;

    //! Get column index by name, or raise exception
    DLLLOCAL int getColIdx(const std::string& name, ExceptionSink* xsink) const;

    //! Build a new DataFrame from a contiguous row range
    DLLLOCAL QoreDataFrame* sliceRows(int64_t start, int64_t count,
        ExceptionSink* xsink) const;

    //! Rebuild col_index from columns vector
    DLLLOCAL void rebuildIndex();
};

//! Makes a DataFrame the private data of an object; takes the reference of \a df
/** Every DataFrame object gets its DataFrame here, so that it reports its values to the garbage collector (see
    QoreDataFrame::attach()).
*/
DLLLOCAL void setDataFramePrivate(QoreObject& obj, QoreDataFrame* df);

} // namespace QoreDataFrameNS

#endif // _QORE_DATAFRAME_QC_DATAFRAME_H
