/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    dataframe-module.cpp

    Qore dataframe module

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "qore/Qore.h"
#include "qore/intern/qore_keyed_hash.h"

#include "QC_DataFrame.h"
#include "QC_DataFrameExpr.h"
#include "QC_GroupedDataFrame.h"
#include "df_atomic_file.h"
#include "df_csv.h"
#include "df_plugin.h"

static void dataframe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);
static void dataframe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns,
    ExceptionSink& xsink);
static void dataframe_module_delete();

extern QoreNamespace DFNS;

#ifdef DEBUG
namespace QoreDataFrameNS {
DLLLOCAL QoreValue f_dbg_parquet_set_disabled_codec(const QoreListNode* params, RuntimeConfig& rc,
    ExceptionSink* xsink);
}
#endif

extern "C" DLLEXPORT void dataframe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "dataframe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "Columnar DataFrame module providing typed, SQL-like data "
                    "manipulation for Qore";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = dataframe_module_init;
    mod_info.ns_init = dataframe_module_ns_init;
    mod_info.del = dataframe_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &DFNS;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}

QoreNamespace DFNS("Qore::DataFrame");

// Forward declarations for hashdecl init functions (generated from ql_dataframe.qpp)
DLLLOCAL TypedHashDecl* init_hashdecl_DataFrameShape(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ColumnStats(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_CsvOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParquetReadOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParquetWriteOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ArrowMemoryPoolInfo(QoreNamespace& ns);

// Global hashdecl pointers (referenced via extern in QPP files)
const TypedHashDecl* hashdeclDataFrameShape;
const TypedHashDecl* hashdeclColumnStats;
const TypedHashDecl* hashdeclCsvOptions;
const TypedHashDecl* hashdeclParquetReadOptions;
const TypedHashDecl* hashdeclParquetWriteOptions;
const TypedHashDecl* hashdeclArrowMemoryPoolInfo;

static void dataframe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the hash tables of the module that are keyed by values use the keyed hash of the process; its key is created
    // here, where a failure is reported, so that constructing such a table later cannot fail (qore#7750)
    if (qore_intern_hash_process_key_check(&xsink)) {
        return;
    }

    // Phase 1: Pre-init classes
    preinitDataFrameClass();
    preinitColumnRefClass();
    preinitRowMaskClass();
    preinitGroupedDataFrameClass();

    // Phase 2: Init hashdecls
    hashdeclDataFrameShape = init_hashdecl_DataFrameShape(DFNS);
    hashdeclColumnStats = init_hashdecl_ColumnStats(DFNS);
    hashdeclCsvOptions = init_hashdecl_CsvOptions(DFNS);
    hashdeclParquetReadOptions = init_hashdecl_ParquetReadOptions(DFNS);
    hashdeclParquetWriteOptions = init_hashdecl_ParquetWriteOptions(DFNS);
    hashdeclArrowMemoryPoolInfo = init_hashdecl_ArrowMemoryPoolInfo(DFNS);

    // Phase 3: Add classes with methods
    DFNS.addSystemClass(initDataFrameClass(DFNS));
    DFNS.addSystemClass(initColumnRefClass(DFNS));
    DFNS.addSystemClass(initRowMaskClass(DFNS));
    DFNS.addSystemClass(initGroupedDataFrameClass(DFNS));

#ifdef DEBUG
    // Debug-only test hook that mutates process-wide state to simulate an unavailable Arrow Parquet codec;
    // restricted to QDOM_PROCESS | QDOM_UNCONTROLLED_API so sandboxed Programs cannot reach it (qore#8537)
    DFNS.addBuiltinVariant("dbg_parquet_set_disabled_codec", QoreDataFrameNS::f_dbg_parquet_set_disabled_codec,
        QCF_NO_FLAGS, QDOM_PROCESS | QDOM_UNCONTROLLED_API, nothingTypeInfo, 1, stringOrNothingTypeInfo,
        QORE_PARAM_NO_ARG, "codec");
    // Debug-only test hook that mutates process-wide state; restricted to QDOM_PROCESS | QDOM_UNCONTROLLED_API
    // (matching QDOM_DEBUG_HOOK in lib/ql_debug.cpp) so sandboxed / locked-down Programs cannot reach it (qore#8522)
    DFNS.addBuiltinVariant("dbg_csv_set_pass1_hook", QoreDataFrameNS::f_dbg_csv_set_pass1_hook, QCF_NO_FLAGS,
        QDOM_PROCESS | QDOM_UNCONTROLLED_API, nothingTypeInfo, 1, codeOrNothingTypeInfo, QORE_PARAM_NO_ARG, "cb");
    // Debug-only one-shot hook between the check of the target of a writer and its open (qore#8548); restricted as
    // the hook above
    DFNS.addBuiltinVariant("dbg_atomic_file_set_open_hook", QoreDataFrameNS::f_dbg_atomic_file_set_open_hook,
        QCF_NO_FLAGS, QDOM_PROCESS | QDOM_UNCONTROLLED_API, nothingTypeInfo, 1, codeOrNothingTypeInfo,
        QORE_PARAM_NO_ARG, "cb");
    // Debug-only counter of the temporary files that writers synced (qore#9460); restricted as the hooks above
    DFNS.addBuiltinVariant("dbg_atomic_file_get_sync_count", QoreDataFrameNS::f_dbg_atomic_file_get_sync_count,
        QCF_NO_FLAGS, QDOM_PROCESS | QDOM_UNCONTROLLED_API, bigIntTypeInfo, 0);
#endif

    registerDataFramePluginTypes(ctx, xsink);
}

static void dataframe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns,
        ExceptionSink& xsink) {
    qns->addNamespace(DFNS.copy());
}

static void dataframe_module_delete() {
#ifdef DEBUG
    QoreDataFrameNS::df_csv_clear_debug_hooks();
    QoreDataFrameNS::df_atomic_file_clear_debug_hooks();
#endif
}
