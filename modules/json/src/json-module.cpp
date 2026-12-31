/*
  Qore json module

  Copyright (C) 2010 - 2026 Qore Technologies

  This library is free software; you can redistribute it and/or
  modify it under the terms of the GNU Lesser General Public
  License as published by the Free Software Foundation; either
  version 2.1 of the License, or (at your option) any later version.

  This library is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  Lesser General Public License for more details.

  You should have received a copy of the GNU Lesser General Public
  License along with this library; if not, write to the Free Software
  Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include "qore-json-module.h"
#include "qore/intern/qore_keyed_hash.h"

#include "QC_JsonRpcClient.h"
#include "QC_JsonSaxParser.h"
#include "QC_JsonSchema.h"
#include "QC_JsonStreamWriter.h"

#include "ql_json.h"
#include "ql_cbor.h"
#include "ql_toon.h"

#include <stdarg.h>

static void json_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);
static void json_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void json_module_delete();

extern QoreNamespace JNS;

extern "C" DLLEXPORT void json_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "json";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "json module";
    mod_info.author = "David Nichols";
    mod_info.url = "http://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = json_module_init;
    mod_info.ns_init = json_module_ns_init;
    mod_info.del = json_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &JNS;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}

QoreNamespace JNS("Qore::Json");

#ifdef DEBUG
static QoreValue f_json_dbg_interrupt_reverse_pass(const QoreListNode* args, RuntimeConfig& rtc,
        ExceptionSink* xsink) {
    json_dbg_interrupt_reverse_pass(HARD_QORE_VALUE_INT(args, 0));
    return QoreValue();
}
#endif

void json_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
   // the hash tables of the module that are keyed by data use the keyed hash of the process; its key is created
   // here, where a failure is reported, so that constructing such a table later cannot fail (qore#7750)
   if (qore_intern_hash_process_key_check(&xsink)) {
      return;
   }
   hashdeclJwtHeader = init_hashdecl_JwtHeader(JNS);
   hashdeclJwtClaims = init_hashdecl_JwtClaims(JNS);
   hashdeclJwtDecodeResult = init_hashdecl_JwtDecodeResult(JNS);
   hashdeclJsonSchemaValidationError = init_hashdecl_JsonSchemaValidationError(JNS);
   hashdeclJsonSchemaValidationResult = init_hashdecl_JsonSchemaValidationResult(JNS);
   hashdeclCborParseOptions = init_hashdecl_CborParseOptions(JNS);
   hashdeclCborParseStats = init_hashdecl_CborParseStats(JNS);
   JNS.addSystemClass(initJsonRpcClientClass(JNS));
   JNS.addSystemClass(initJsonSaxParserClass(JNS));
   JNS.addSystemClass(initJsonSchemaClass(JNS));
   JNS.addSystemClass(initJsonStreamWriterClass(JNS));
   init_json_functions(JNS);
   init_json_constants(JNS);
#ifdef DEBUG
   // for the module's tests, in a debug build only: makes the n-th check of the reverse pass of the string escape in the
   // current thread's next serialization in a sandbox request an interrupt of the sandbox (0: off)
   JNS.addBuiltinVariant("json_dbg_interrupt_reverse_pass", f_json_dbg_interrupt_reverse_pass, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "check");
#endif
   init_cbor_functions(JNS);
   init_cbor_constants(JNS);
#ifdef DEBUG
   JNS.addBuiltinVariant("dbg_cbor_set_skip_precheck",
       +[](const QoreListNode* args, RuntimeConfig&, ExceptionSink*) -> QoreValue {
           qore_cbor_dbg_set_skip_precheck(get_param_value(args, 0).getAsBool());
           return QoreValue();
       },
       QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
       boolTypeInfo, QORE_PARAM_NO_ARG, "skip");
#endif
   init_toon_functions(JNS);
#ifdef DEBUG
   JNS.addBuiltinVariant("dbg_toon_last_peek_steps",
       +[](const QoreListNode*, RuntimeConfig&, ExceptionSink*) -> QoreValue {
           return qore_toon_dbg_last_peek_steps();
       },
       QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 0);
   JNS.addBuiltinVariant("dbg_toon_table_limit",
       +[](const QoreListNode* args, RuntimeConfig&, ExceptionSink*) -> QoreValue {
           return qore_toon_dbg_table_limit(get_param_value(args, 0).getAsBigInt(),
               get_param_value(args, 1).getAsBigInt(), get_param_value(args, 2).getAsBool());
       },
       QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 3,
       bigIntTypeInfo, QORE_PARAM_NO_ARG, "max_table_bytes",
       bigIntTypeInfo, QORE_PARAM_NO_ARG, "text_size",
       boolTypeInfo, QORE_PARAM_NO_ARG, "sandboxed");
#endif
}

void json_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
   qns->addNamespace(JNS.copy());
}

void json_module_delete() {
}
