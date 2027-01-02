/* -*- indent-tabs-mode: nil -*- */
/*
    QoreNamespace.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <memory>
#include <mutex>
#include <string>

#include "qore/intern/ParserSupport.h"
#include "qore/intern/QoreRegexBase.h"
#include "qore/intern/ssl_constants.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/QoreRegex.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

// include files for default object classes
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QC_EventLoop.h"
#include "qore/intern/QC_EventNotifier.h"
#include "qore/intern/QC_LoggerInterfaceBase.h"
#include "qore/intern/QC_AsyncIoController.h"
#include "qore/intern/QC_SSLCertificate.h"
#include "qore/intern/QC_SSLTrustStore.h"
#include "qore/intern/QC_SSLPrivateKey.h"
#include "qore/intern/QC_ProgramControl.h"
#include "qore/intern/QC_Program.h"
#include "qore/intern/QC_DebugProgram.h"
#include "qore/intern/QC_Breakpoint.h"
#include "qore/intern/QC_Expression.h"
#include "qore/intern/QC_Regex.h"
#include "qore/intern/QC_RegexSubst.h"
#include "qore/intern/QC_RegexExtract.h"
#include "qore/intern/QC_File.h"
#include "qore/intern/QC_Dir.h"
#include "qore/intern/QC_GetOpt.h"
#include "qore/intern/QC_CallContext.h"
#include "qore/intern/QC_FtpClient.h"
#include "qore/intern/QC_HTTPClient.h"
#include "qore/intern/QC_TermIOS.h"
#include "qore/intern/QC_TimeZone.h"
#include "qore/intern/QC_TreeMap.h"
#include "qore/intern/QC_Serializable.h"
#include "qore/intern/QC_SandboxSerializable.h"
#include "qore/intern/QC_AbstractPollableIoObjectBase.h"
#include "qore/intern/QC_SendRateMonitor.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QC_FilePollOperation.h"
#include "qore/intern/QC_SandboxManager.h"
#include "qore/intern/QC_HostAttestation.h"
#include "qore/intern/QoreSandboxNetworkLease.h"
#include "qore/intern/QC_QoreParseOptions.h"
#include "qore/intern/QC_Channel.h"
#include "qore/intern/QC_ChannelIterator.h"

#include "qore/intern/QC_Datasource.h"
#include "qore/intern/QC_SqlMutationDeclaration.h"
#include "qore/intern/QC_DatasourcePool.h"
#include "qore/intern/QC_SQLStatement.h"

// functions
#include "qore/intern/ql_time.h"
#include "qore/intern/ql_lib.h"
#ifdef QORE_HAVE_ALLOC_TRACKING
DLLLOCAL void init_alloc_tracking_functions(QoreNamespace& ns);
#endif
#include "qore/intern/ql_math.h"
#include "qore/intern/ql_type.h"
#include "qore/intern/ql_env.h"
#include "qore/intern/ql_string.h"
#include "qore/intern/ql_pwd.h"
#include "qore/intern/ql_misc.h"
#include "qore/intern/QoreHttpBodyCharset.h"
#include "qore/intern/ql_websocket.h"
#include "qore/intern/ql_list.h"
#include "qore/intern/ql_thread.h"
#include "qore/intern/QoreCancelScope.h"
#include "qore/intern/ql_crypto.h"
#include "qore/intern/QorePasswordHash.h"
#include "qore/intern/ql_object.h"
#include "qore/intern/ql_file.h"
#include "qore/intern/ql_compression.h"

#include "qore/intern/QoreTeardownIteration.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif // DEBUG

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

namespace {
class ParseCommitRuntimeInitFlagHelper {
public:
    ParseCommitRuntimeInitFlagHelper(QoreProgram* pgm)
            : p(pgm ? qore_program_private::get(*pgm) : nullptr),
            old(p ? p->parse_commit_runtime_init.load() : false) {
        if (p) {
            p->parse_commit_runtime_init = true;
        }
    }

    ~ParseCommitRuntimeInitFlagHelper() {
        if (p) {
            p->parse_commit_runtime_init = old;
        }
    }

private:
    qore_program_private* p;
    bool old;
};
}

DLLLOCAL QoreClass* initReadOnlyFileClass(QoreNamespace& ns);

DLLLOCAL QoreClass* initAbstractDatasourceClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractSQLStatementClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initColumnarResultClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractQuantifiedIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractBidirectionalIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractQuantifiedBidirectionalIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initListIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initListReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_KeyValueInfo(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashKeyIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashKeyReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashPairIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashPairReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectKeyIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectKeyReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectPairIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initObjectPairReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashListIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHashListReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initListHashIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initListHashReverseIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractLineIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFileLineIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initDataLineIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initInputStreamLineIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initSingleValueIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initRangeIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringSplitIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringRegexSplitIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initRegexMatchIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringCharIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringIteratorClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initScannerClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStreamBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initBinaryInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFileInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initEncodingConversionInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initEncodingConversionOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initBinaryOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStringOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFileOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStreamPipeClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initDigestClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initWebSocketCloseRecordClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initPipeInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initPipeOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStreamWriterClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStreamReaderClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initBufferedStreamReaderClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initTransformClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initTransformInputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initTransformOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStdoutOutputStreamClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initStderrOutputStreamClass(QoreNamespace& ns);
DLLLOCAL void preinitAbstractPollOperationClass();
DLLLOCAL QoreClass* initAbstractPollOperationClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initDelegatingPollOperationClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFtpControlPollOperationClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFtpPortAcceptPollOperationClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFtpDataPollOperationClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractHttpPollConnectionClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpIdlePollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpKeepAlivePollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFastCellClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initFastResponseSlotClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpFastRoutesClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpAcceptPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp2PollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpWebSocketPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initWebSocketClientPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initPollPipelineClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp1ClientPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp3ClientPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp3ServerPollOperationClass(QoreNamespace& ns);
extern QoreClass* QC_HTTP3SERVERPOLLOPERATION;
DLLLOCAL QoreClass* initHttpConnectionSlotClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpConnectionLimitClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp2ClientPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpClientPingPollOperationBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpClientConnectionBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpClientConnectionManagerBaseClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttp1ConnectionClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initAbstractPollableIoObjectClass(QoreNamespace& ns);

DLLLOCAL void init_type_constants(QoreNamespace& ns);
DLLLOCAL void init_compression_constants(QoreNamespace& ns);
DLLLOCAL void init_crypto_constants(QoreNamespace& ns);
DLLLOCAL void init_misc_constants(QoreNamespace& ns);
DLLLOCAL void init_string_constants(QoreNamespace& ns);
DLLLOCAL void init_option_constants(QoreNamespace& ns);
DLLLOCAL void init_math_constants(QoreNamespace& ns);
DLLLOCAL void init_qore_constants(QoreNamespace& ns);
DLLLOCAL void init_errno_constants(QoreNamespace& ns);
DLLLOCAL void init_lib_constants(QoreNamespace& ns);

DLLLOCAL void init_dbi_functions(QoreNamespace& ns);
DLLLOCAL void init_dbi_constants(QoreNamespace& ns);

// constants defined in pseudo-class implementations
DLLLOCAL void init_QC_Number_constants(QoreNamespace& ns);

DLLLOCAL void preinitTimeZoneClass();
DLLLOCAL void preinitInputStreamClass();
DLLLOCAL void preinitOutputStreamClass();
DLLLOCAL void preinitAbstractPollableIoObjectClass();
DLLLOCAL void preinitSocketClass();
DLLLOCAL void preinitDatasourceCreatorSnapshotClass();

StaticSystemNamespace* staticSystemNamespace;

// the structured information of runtime errors that match a language trap; see QoreRuntimeDiagnostic.h
const TypedHashDecl* hashdeclRuntimeDiagnosticInfo = nullptr;
const TypedHashDecl* hashdeclImmediateCallerInfo = nullptr;
const TypedHashDecl* hashdeclSandboxNetworkFixture = nullptr;
const TypedHashDecl* hashdeclSandboxTimeZonePathInfo = nullptr;
const TypedHashDecl* hashdeclSandboxCpuPeriodInfo = nullptr;
const TypedHashDecl* hashdeclSandboxCallCpuInfo = nullptr;
const TypedHashDecl* hashdeclSandboxAsyncQueueInfo = nullptr;
const TypedHashDecl* hashdeclSandboxAccessRefusalInfo = nullptr;
// the hashdecls of the data breakpoints of the debugger (qore#5565)
const TypedHashDecl* hashdeclDataBreakpointTarget = nullptr;
const TypedHashDecl* hashdeclDataBreakpointHit = nullptr;
const TypedHashDecl* hashdeclDataBreakpointInfo = nullptr;
//! the cancellation request of a thread (THREAD-CANCELLED); see qore_make_thread_cancel_info()
const TypedHashDecl* hashdeclThreadCancelInfo = nullptr;
const TypedHashDecl* hashdeclThreadCpuTimeInfo = nullptr;
// password hashing; see QorePasswordHash.h
const TypedHashDecl* hashdeclPasswordHashOptions = nullptr;
const TypedHashDecl* hashdeclPasswordHashInfo = nullptr;
const QoreEnumDecl* enumPasswordHashAlgorithm = nullptr;

const TypedHashDecl* hashdeclStatInfo,
    * hashdeclDirStatInfo,
    * hashdeclFilesystemInfo,
    * hashdeclDateTimeInfo,
    * hashdeclIsoWeekInfo,
    * hashdeclCallStackInfo,
    * hashdeclKeyValueInfo,
    * hashdeclExceptionInfo,
    * hashdeclStatementInfo,
    * hashdeclStepInTargetInfo,
    * hashdeclJumpTargetInfo,
    * hashdeclNetIfInfo,
    * hashdeclScanStatsInfo,
    * hashdeclScanWaitInfo,
    * hashdeclSourceLocationInfo,
    * hashdeclParseDiagnosticSpanInfo,
    * hashdeclParseDiagnosticRelatedLocationInfo,
    * hashdeclParseDiagnosticEditInfo,
    * hashdeclParseDiagnosticFixInfo,
    * hashdeclParseDiagnosticInfo,
    * hashdeclSerializationInfo,
    * hashdeclObjectSerializationInfo,
    * hashdeclIndexedObjectSerializationInfo,
    * hashdeclHashSerializationInfo,
    * hashdeclListSerializationInfo,
    * hashdeclUrlInfo,
    * hashdeclHttpContentTypeInfo,
    * hashdeclModuleParseOptionMaskInfo,
    * hashdeclFtpResponseInfo,
    * hashdeclFtpEntryInfo,
    * hashdeclExtraPollFdInfo,
    * hashdeclSocketPollInfo,
    * hashdeclDatagramInfo,
    * hashdeclQuicGoawayStateInfo,
    * hashdeclLingeringCloseInfo,
    * hashdeclPeerCredentialsInfo,
    * hashdeclPipeInfo,
    * hashdeclSSLKeyOptions,
    * hashdeclSSLCertificateOptions,
    * hashdeclSseMessageInfo,
    * hashdeclPortRangeInfo,
    * hashdeclFilesystemPathInfo,
    * hashdeclFilesystemSecurityConfigInfo,
    * hashdeclNetworkSecurityConfigInfo,
    * hashdeclSandboxConfigInfo,
    * hashdeclSocketPollOperationInfo,
    * hashdeclHttpRedirectInfo,
    * hashdeclSocketPollResultInfo,
    * hashdeclSocketPollStateInfo,
    * hashdeclEventPollInfo,
    * hashdeclTimerEventInfo,
    * hashdeclRegexMatchInfo,
    * hashdeclFormatBounds,
    * hashdeclUnicodeByteOrderInfo,
    * hashdeclSqlMutationInfo,
    * hashdeclSqlMutationEventInfo,
    * hashdeclSqlMutationDecisionInfo;

const QoreEnumDecl* enumHTTP2Mode;
const QoreEnumDecl* enumHTTP3Mode;
const QoreEnumDecl* enumTlsVerifyMode;
const QoreEnumDecl* enumExecMode;
const QoreEnumDecl* enumDateUnit;
const QoreEnumDecl* enumUrlParseMode;
const TypedHashDecl* hashdeclUrlParseWarningInfo;

DLLLOCAL void init_context_functions(QoreNamespace& ns);
DLLLOCAL void init_RangeIterator_functions(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_HTTP2Mode(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_HTTP3Mode(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_TlsVerifyMode(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_ExecMode(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_DateUnit(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_UrlParseMode(QoreNamespace& ns);

GVEntryBase::GVEntryBase(const QoreProgramLocation* loc, char* n, const QoreTypeInfo* typeInfo,
        QoreParseTypeInfo* parseTypeInfo, qore_var_t type) :
    name(new NamedScope(n)),
    var(typeInfo
        ? new Var(loc, name->getIdentifier(), typeInfo, false, type == VT_THREAD_LOCAL)
        : new Var(loc, name->getIdentifier(), parseTypeInfo, type == VT_THREAD_LOCAL)
    ) {
    var->assignModule();
}

void GVEntryBase::clear() {
    //printd(5, "GVEntryBase::clear() name: '%s' var: %p '%s'\n", name->ostr, var, var ? var->getName() : "n/a");
    delete name;
    if (var) {
        var->deref(nullptr);
        var = nullptr;
    }
}

#ifdef DEBUG
namespace {
//! the namespaces created with QoreNamespace(const char*) that exist; see qore_count_late_module_namespaces()
/** The registry is never destroyed: the C++ static destructors of module namespaces can run after those of this
    library
*/
struct NamedNamespaceRegistry {
    std::mutex m;
    // a child process created with fork() can take the lock (see QoreForkHandlers.h)
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_DEBUG_REGISTRIES, "named_namespaces"};
    std::set<const QoreNamespace*> set;
};

QoreNeverDestroyed<NamedNamespaceRegistry> named_ns_registry_storage;

NamedNamespaceRegistry& named_ns_registry() {
    return named_ns_registry_storage.value;
}
}
#endif

QoreNamespace::QoreNamespace(const char* n) : priv(new qore_ns_private(this, n)) {
#ifdef DEBUG
    try {
        NamedNamespaceRegistry& reg = named_ns_registry();
        std::lock_guard<std::mutex> lock(reg.m);
        reg.set.insert(this);
    } catch (...) {
        // the namespace is only left out of the debug count
    }
#endif
}

QoreNamespace::QoreNamespace(const QoreNamespace& old, const QoreParseOptions& po) : priv(new qore_ns_private(*old.priv, po, this)) {
}

QoreNamespace::QoreNamespace(qore_ns_private* p) : priv(p) {
    if (p) {
        p->ns = this;
    }
}

QoreNamespace::~QoreNamespace() {
#ifdef DEBUG
    try {
        NamedNamespaceRegistry& reg = named_ns_registry();
        std::lock_guard<std::mutex> lock(reg.m);
        reg.set.erase(this);
    } catch (...) {
        // locking failed; a destructor cannot throw, and the registry only serves the debug count
        assert(false);
    }
#endif
    delete priv;
}

unsigned qore_count_late_module_namespaces(bool report) {
    unsigned count = 0;
#ifdef DEBUG
    NamedNamespaceRegistry& reg = named_ns_registry();
    std::unique_lock<std::mutex> lock(reg.m, std::try_to_lock);
    if (!lock) {
        // qore_cleanup() runs in the last thread; another thread holding the lock now is a bug
        assert(false);
        return count;
    }
    for (const QoreNamespace* ns : reg.set) {
        const qore_ns_private* p = qore_ns_private::get(*ns);
        // an attached namespace is released with its parent, and a registered one when its module is deleted
        if (p->parent || p->root || p->module_owned || p->isReleased()) {
            continue;
        }
        ++count;
        if (report) {
            fprintf(stderr, "[TEARDOWN] namespace '%s' is not registered with QoreModuleInfo::ns; its C++ static "
                "destructor releases it after qore_cleanup()\n", p->path.c_str());
        }
    }
#else
    (void)report;
#endif
    return count;
}

QoreProgram* QoreNamespace::getProgram() const {
    return priv->getProgram();
}

const char* QoreNamespace::getModuleName() const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->getModuleName();
}

bool QoreNamespace::isFromModule(const char* mod) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->isFromModule(mod);
}

size_t QoreNamespace::getModuleCount() const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->getModuleNames().size();
}

const char* QoreNamespace::getName() const {
   return priv->name.c_str();
}

void QoreNamespace::setClassHandler(q_ns_class_handler_t class_handler) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    priv->setClassHandler(class_handler);
}

//! A marking event of a declaration that a binary module adds to a namespace that a Program owns (qore#7540)
/** Started when it is made (qore_root_ns_private::beginRuntimeMarking()); the declaration is marked before it is
    published, and complete() completes the event once it is: if that does not happen (an allocation failed), the
    event stays pending, and the next one on the root namespace completes it
*/
class RuntimeMarkingHelper {
public:
    //! the types of the declarations marked
    type_vec_t marked_types;
    //! the declarations marked, which reference the binary module declarations that they name at once (qore#7649)
    std::vector<QoreTypeOwner*> marked_owners;

    DLLLOCAL RuntimeMarkingHelper(qore_ns_private& ns) : rns(ns.ownedByProgram() ? ns.getRoot() : nullptr) {
        if (rns) {
            full = rns->beginRuntimeMarking();
            start = rns->runtimeVariantCount();
        }
    }

    //! Returns true if the namespace is owned by a Program
    DLLLOCAL explicit operator bool() const {
        return rns;
    }

    //! Completes the event
    DLLLOCAL void complete() {
        if (rns) {
            // as in markProgramLocal(): a declaration of a Program references the binary module declarations that it
            // names from its first batch, which a declaration marked now has only at its Program's teardown, possibly
            // after the module is deleted, and the declarations of other Programs that it names; taken before the rest
            // of the event (qore#7540, qore#7649, qore#7680)
            rns->takeRuntimeRefs(marked_owners);
            rns->completeRuntimeMarking(marked_types, start, full);
        }
    }

private:
    qore_root_ns_private* rns;
    bool full = false;
    size_t start = 0;
};

void QoreNamespace::addSystemHashDecl(TypedHashDecl* hd) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    // set sys and pub flags
    typed_hash_decl_private::get(*hd)->setSystemPublic();
    // a hashdecl added to a namespace that a Program owns is owned by that Program (qore#7540); it is marked before it
    // is published, and the marking event is completed after (RuntimeMarkingHelper)
    RuntimeMarkingHelper rmh(*priv);
    if (rmh) {
        typed_hash_decl_private::get(*hd)->setProgramLocal(rmh.marked_types, rmh.marked_owners);
    }
    typed_hash_decl_private::get(*hd)->setNamespace(priv);
    if (priv->hasLocation()) {
        const std::string& loc = priv->getPathString();
        typed_hash_decl_private::get(*hd)->setLocationPath(loc);
    }
#ifdef DEBUG
    if (priv->hashDeclList.add(hd))
        assert(false);
    else {
        assert(!priv->classList.find(hd->getName()));
    }
#else
    priv->hashDeclList.add(hd);
#endif
    rmh.complete();
#ifdef DEBUG
    // a declaration of a namespace that no Program owns takes no reference to a mortal declaration that it names
    // (qore#7680)
    if (!rmh && priv->getRoot() && qore_runtime_mortal_decls_exist()) {
        qore_dbg_check_unowned_names(&typed_hash_decl_private::get(*hd)->type_owner);
    }
#endif

    // see if namespace is attached to the root
    qore_root_ns_private* rns = priv->getRoot();
    if (!rns)
        return;

    //printd(5, "QoreNamespace::addSystemHashDecl() adding '%s' %p to hashdecl map %p in ns '%s'\n", hd->getName(), hd, &rns->thdmap, priv->name.c_str());
    rns->thdmap.update(hd->getName(), priv, hd);
}

void QoreNamespace::addSystemEnum(QoreEnumDecl* enumdecl) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    qore_enum_decl_private* enum_priv = qore_enum_decl_private::get(*enumdecl);

    // set sys and pub flags
    if (!enum_priv->isSystem()) {
        enum_priv->setSystemPublic();
    }
    enum_priv->setNamespace(priv);
    if (priv->hasLocation()) {
        enum_priv->setLocationPath(priv->getPathString());
    }
    // an enum added to a namespace that a Program owns is owned by that Program (qore#7540)
    RuntimeMarkingHelper rmh(*priv);
    if (rmh) {
        enum_priv->setProgramLocal(rmh.marked_types, rmh.marked_owners);
    }

#ifdef DEBUG
    if (priv->enumList.add(enumdecl)) {
        assert(false);
    } else {
        assert(!priv->classList.find(enumdecl->getName()));
    }
#else
    priv->enumList.add(enumdecl);
#endif
    rmh.complete();

    bool new_ns = false;
    qore_ns_private* enum_ns_priv = nullptr;
    QoreNamespace* existing_ns = priv->nsl.find(enumdecl->getName());
    if (existing_ns) {
        enum_ns_priv = qore_ns_private::get(*existing_ns);
    } else {
        QoreNamespace* enum_ns = new QoreNamespace(enumdecl->getName());
        enum_ns_priv = qore_ns_private::get(*enum_ns);
        new_ns = true;
        priv->nsl.runtimeAdd(enum_ns, priv);
    }

    if (enum_priv->isPublic()) {
        enum_ns_priv->setPublic();
    }

    enum_ns_priv->addEnumMemberConstants(*enum_priv);

    qore_root_ns_private* rns = priv->getRoot();
    if (rns && new_ns) {
        rns->rebuildIndexes(enum_ns_priv);
    }
    if (!rns) {
        return;
    }
    rns->edmap.update(enumdecl->getName(), priv, enumdecl);
}

// public; called during library initialization and, at runtime, from a binary module's namespace initialization,
// which QoreBuiltinModule::addToProgramImpl() runs under the target root's runtime namespace write lock
void QoreNamespace::addSystemClass(QoreClass* oc) {
    QORE_TRACE("QoreNamespace::addSystemClass()");
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());

    oc->setSystem();
    // a class added to a namespace that a Program owns is owned by that Program (qore#7540): it is marked before it is
    // published, and the marking event is completed after
    RuntimeMarkingHelper rmh(*priv);
    if (qore_class_private::get(*oc)->setNamespaceConditional(priv)) {
        // generate builtin class signature: it names the location of the namespace of the class, which is not known
        // yet for a namespace that a binary module creates in its initialization and adds to Programs later; for
        // such a namespace, the signature names the namespace of the path that the class was created with, its
        // documented location, if that path ends in its name, so that the classes of the same name in such namespaces
        // created with the same path have different signatures (qore#8665); the signature is made once, before the
        // class is published, and does not change when the namespace gets its location
        std::string path;
        if (priv->hasLocation() || !qore_class_private::get(*oc)->getCreatedNamespacePath(path)) {
            priv->getPath(path);
        }
        qore_class_private::get(*oc)->finalizeBuiltin(path.c_str());
        if (rmh) {
            qore_class_private::get(*oc)->setProgramLocal(rmh.marked_types, rmh.marked_owners);
        }
    } else {
        assert(qore_class_private::get(*oc)->initialized);
    }

#ifdef DEBUG
    if (priv->classList.add(oc)) {
        assert(false);
    } else {
        assert(!priv->hashDeclList.find(oc->getName()));
    }
#else
    priv->classList.add(oc);
#endif
    rmh.complete();
#ifdef DEBUG
    // a declaration of a namespace that no Program owns takes no reference to a mortal declaration that it names: it
    // would keep it until library cleanup; a module must add it to the Program's own namespace (qore#7680)
    if (!rmh && priv->getRoot() && qore_runtime_mortal_decls_exist()) {
        qore_dbg_check_unowned_names(&qore_class_private::get(*oc)->type_owner);
    }
#endif
    // code in other threads can reach the class from now on, or when the module being initialized returns from its
    // initialization (issue #6422)
    qore_class_private::get(*oc)->systemClassCommitted();

    // see if namespace is attached to the root
    qore_root_ns_private* rns = priv->getRoot();
    if (!rns) {
        return;
    }

    //printd(5, "QoreNamespace::addSystemClass() adding '%s' %p to classmap %p in ns '%s'\n", oc->getName(), oc,
    //    &rns->clmap, priv->name.c_str());
    rns->clmap.update(oc->getName(), priv, oc);
}

void QoreNamespace::addNamespace(QoreNamespace* ns) {
    // the public API is called by binary modules on namespaces of running Programs: a write to one attached to a
    // root namespace excludes the threads reading it, such as one importing a module from that Program
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    priv->addNamespace(ns->priv);
}

void QoreNamespace::addInitialNamespace(QoreNamespace* ns) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    priv->addNamespace(ns->priv);
}

qore_ns_private::qore_ns_private(const QoreProgramLocation* loc) : loc(loc), pub(false), builtin(false),
        constant(this) {
    new QoreNamespace(this);
    name = parse_pop_ns_name(path);
    setModuleName();

    assert(name.rfind("::") == std::string::npos);
    assert(path.rfind("::", 0) == 0);
    assert(path.rfind("::::", 0) == std::string::npos);
}

qore_ns_private::~qore_ns_private() {
    // the namespace of a module is purged when the module is deleted, before the types are freed; one destroyed
    // afterwards with content (by its C++ static destructor) would release Qore values after their types
    assert(!module_owned || !qore_types_deleted.load(std::memory_order_acquire) || isReleased());
    // a namespace block destroyed without being added (refused, or deleted by the parser's error recovery): the pending
    // function map refers to none of its functions from now on (qore#9784)
    if (pend_func_root && !getRoot()) {
        pend_func_root->parseReleaseFunctions(*this);
    }
    purge();

    // Clean up typedef entries
    for (auto& i : typedefMap) {
        delete i.second;
    }

    // the location set once by setLocation() (qore#8665)
    delete location.load(std::memory_order_acquire);
}

//! Collects the mortal declarations of the namespace tree \a old that its copy \a copy (nullptr if the namespace was
//! not copied) does not have (qore#7607)
static void collect_left_out_decls(const qore_ns_private& old, const qore_ns_private* copy,
        std::vector<const QoreClass*>& classes, std::vector<const TypedHashDecl*>& hashdecls,
        std::vector<const QoreEnumDecl*>& enums) {
    {
        ConstClassListIterator cli(old.classList);
        while (cli.next()) {
            const QoreClass* qc = cli.get();
            if (!qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner.isTypeOwnerSystem()
                && (!copy || !copy->classList.find(cli.getName()))) {
                classes.push_back(qc);
            }
        }
    }
    {
        ConstHashDeclListIterator hli(old.hashDeclList);
        while (hli.next()) {
            const TypedHashDecl* hd = hli.get();
            if (!typed_hash_decl_private::get(*hd)->type_owner.isTypeOwnerSystem()
                && (!copy || !copy->hashDeclList.find(hli.getName()))) {
                hashdecls.push_back(hd);
            }
        }
    }
    {
        ConstEnumListIterator eli(old.enumList);
        while (eli.next()) {
            const QoreEnumDecl* ed = eli.get();
            // a copy of an enum keeps its original only if it is a binary module's (unlike that of a class or a
            // hashdecl), so the parent's enum is kept also when it is copied
            if (!qore_enum_decl_private::get(*ed)->type_owner.isTypeOwnerSystem()) {
                enums.push_back(ed);
            }
        }
    }
    for (const auto& i : old.nsl.nsmap) {
        const qore_ns_private* csub = nullptr;
        if (copy) {
            auto ci = copy->nsl.nsmap.find(i.first);
            if (ci != copy->nsl.nsmap.end()) {
                csub = qore_ns_private::get(*ci->second);
            }
        }
        collect_left_out_decls(*qore_ns_private::get(*i.second), csub, classes, hashdecls, enums);
    }
    // the namespaces that a run-time merge kept are copied whole with the namespace that keeps them (qore#7530)
    if (!copy) {
        for (const QoreNamespace* rns : old.retained_ns) {
            collect_left_out_decls(*qore_ns_private::get(*rns), nullptr, classes, hashdecls, enums);
        }
    }
}

void qore_root_ns_private::refLeftOutDecls(const qore_root_ns_private& src) {
    assert(!left_out_decl_refs);
    // a Program created without a parent copies the static system namespace, whose declarations are not mortal
    if (!src.pgm) {
        return;
    }
    std::vector<const QoreClass*> classes;
    std::vector<const TypedHashDecl*> hashdecls;
    std::vector<const QoreEnumDecl*> enums;
    collect_left_out_decls(src, this, classes, hashdecls, enums);
    // the declarations that the parent keeps for what it inherited, which this Program inherits too; they are not in
    // the parent's namespaces, so they are distinct from those collected above
    if (src.left_out_decl_refs) {
        src.left_out_decl_refs->getDecls(classes, hashdecls, enums);
    }
    if (classes.empty() && hashdecls.empty() && enums.empty()) {
        return;
    }
    std::unique_ptr<QoreTypeDeclRefs> refs(new QoreTypeDeclRefs);
    refs->addMortalDecls(classes, hashdecls, enums);
    left_out_decl_refs = std::move(refs);
}

QoreProgram* qore_ns_private::getProgram() const {
    const qore_root_ns_private* rns = getRoot();
    return rns ? rns->pgm : nullptr;
}

void qore_ns_private::setPublic() {
    pub = true;
    //printd(5, "qore_ns_private::setPublic() this: %p '%s::' pub:%d\n", this, name.c_str(), pub);
}

void qore_ns_private::setClassHandler(q_ns_class_handler_t n_class_handler) {
    class_handler = n_class_handler;

    // register namespace with class handler in the root namespace
    qore_root_ns_private* rootns = getRoot();
    if (rootns)
        rootns->nshlist.add(this);
}

void qore_ns_private::runtimeImportSystemClasses(const qore_ns_private& source, qore_root_ns_private& rns,
        ExceptionSink* xsink) {
    assert(xsink);
    if (classList.importSystemClasses(source.classList, this, xsink)) {
        rns.runtimeRebuildClassIndexes(this);
    }

    if (*xsink) {
        return;
    }

    // add sub namespaces
    for (nsmap_t::const_iterator i = source.nsl.nsmap.begin(), e = source.nsl.nsmap.end(); i != e; ++i) {
        QoreNamespace* nns = nsl.find(i->first);
        bool created = false;
        if (!nns) {
            qore_ns_private* npns = new qore_ns_private(i->first.c_str(), *i->second->priv);
            nns = npns->ns;
            nns->priv->imported = true;
            nns = nsl.runtimeAdd(nns, this)->ns;
            created = true;
        }

        nns->priv->runtimeImportSystemClasses(*i->second->priv, rns, xsink);
        //printd(5, "qore_ns_private::runtimeImportSystemClasses() this: %p '%s::' imported %p '%s::'\n", this,
        //    name.c_str(), ns, ns->getName());
        if (*xsink) {
            break;
        }
        if (created && nns->priv->isEmpty()) {
            nsmap_t::iterator ni = nsl.nsmap.find(i->first);
            assert(ni != nsl.nsmap.end() && ni->second == nns);
            nsl.nsmap.erase(ni);
            delete nns;
        }
    }
}

void qore_ns_private::runtimeImportSystemHashDecls(const qore_ns_private& source, qore_root_ns_private& rns,
        ExceptionSink* xsink) {
    assert(xsink);
    if (hashDeclList.importSystemHashDecls(source.hashDeclList, this, xsink))
        rns.runtimeRebuildHashDeclIndexes(this);

    if (*xsink)
        return;

    // add sub namespaces
    for (nsmap_t::const_iterator i = source.nsl.nsmap.begin(), e = source.nsl.nsmap.end(); i != e; ++i) {
        QoreNamespace* nns = nsl.find(i->first);
        bool created = false;
        if (!nns) {
            qore_ns_private* npns = new qore_ns_private(i->first.c_str(), *i->second->priv);
            nns = npns->ns;
            nns->priv->imported = true;
            nns = nsl.runtimeAdd(nns, this)->ns;
            created = true;
        }

        nns->priv->runtimeImportSystemHashDecls(*i->second->priv, rns, xsink);
        //printd(5, "qore_ns_private::runtimeImportSystemHashDecls() this: %p '%s::' imported %p '%s::'\n", this,
        //    name.c_str(), ns, ns->getName());
        if (*xsink) {
            break;
        }
        if (created && nns->priv->isEmpty()) {
            nsmap_t::iterator ni = nsl.nsmap.find(i->first);
            assert(ni != nsl.nsmap.end() && ni->second == nns);
            nsl.nsmap.erase(ni);
            delete nns;
        }
    }
}

void qore_ns_private::runtimeImportSystemConstants(const qore_ns_private& source, qore_root_ns_private& rns,
        ExceptionSink* xsink) {
    assert(xsink);
    if (constant.importSystemConstants(source.constant, xsink))
        rns.runtimeRebuildConstantIndexes(this);

    if (*xsink)
        return;

    // the enum types come with their members, which are constants, unless the Program has no enums (PO_NO_ENUM)
    if (!(getProgram()->getParseOptions64() & PO_NO_ENUM)) {
        if (enumList.importSystemEnums(source.enumList, this, xsink)) {
            rns.runtimeRebuildEnumIndexes(this);
        }
        if (*xsink) {
            return;
        }
    }

    // add sub namespaces
    for (nsmap_t::const_iterator i = source.nsl.nsmap.begin(), e = source.nsl.nsmap.end(); i != e; ++i) {
        QoreNamespace* nns = nsl.find(i->first);
        bool created = false;
        if (!nns) {
            qore_ns_private* npns = new qore_ns_private(i->first.c_str(), *i->second->priv);
            nns = npns->ns;
            nns->priv->imported = true;
            nns = nsl.runtimeAdd(nns, this)->ns;
            created = true;
        }

        nns->priv->runtimeImportSystemConstants(*i->second->priv, rns, xsink);
        //printd(5, "qore_ns_private::runtimeImportSystemConstants() this: %p '%s::' imported %p '%s::'\n", this,
        //   name.c_str(), ns, ns->getName());
        if (*xsink) {
            break;
        }
        if (created && nns->priv->isEmpty()) {
            nsmap_t::iterator ni = nsl.nsmap.find(i->first);
            assert(ni != nsl.nsmap.end() && ni->second == nns);
            nsl.nsmap.erase(ni);
            delete nns;
        }
    }
}

void qore_ns_private::runtimeImportSystemFunctions(const qore_ns_private& source, qore_root_ns_private& rns,
        ExceptionSink* xsink) {
    assert(xsink);
    if (func_list.importSystemFunctions(source.func_list, this, xsink))
        rns.runtimeRebuildFunctionIndexes(this);

    if (*xsink)
        return;

    // add sub namespaces
    for (nsmap_t::const_iterator i = source.nsl.nsmap.begin(), e = source.nsl.nsmap.end(); i != e; ++i) {
        QoreNamespace* nns = nsl.find(i->first);
        bool created = false;
        if (!nns) {
            qore_ns_private* npns = new qore_ns_private(i->first.c_str(), *i->second->priv);
            nns = npns->ns;
            nns->priv->imported = true;
            nns = nsl.runtimeAdd(nns, this)->ns;
            created = true;
        }

        nns->priv->runtimeImportSystemFunctions(*i->second->priv, rns, xsink);
        //printd(5, "qore_ns_private::runtimeImportSystemFunctions() this: %p '%s::' imported %p '%s::'\n", this,
        //    name.c_str(), ns, ns->getName());
        if (*xsink) {
            break;
        }
        if (created && nns->priv->isEmpty()) {
            nsmap_t::iterator ni = nsl.nsmap.find(i->first);
            assert(ni != nsl.nsmap.end() && ni->second == nns);
            nsl.nsmap.erase(ni);
            delete nns;
        }
    }
}

FunctionEntry* qore_ns_private::addPendingVariantIntern(const char* fname, AbstractQoreFunctionVariant* v,
        bool& new_func) {
    SimpleRefHolder<AbstractQoreFunctionVariant> vh(v);

    if (!imported && !pub && v->isModulePublic() && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(),
            *v->getUserVariantBase()->getUserSignature()->getParseLocation(), QP_WARN_INVALID_OPERATION,
            "INVALID-OPERATION", "function variant '%s::%s(%s)' is declared public but the enclosing namespace "
            "'%s::' is not public", name.c_str(), fname, v->getSignature()->getSignatureText(), name.c_str());

    FunctionEntry* fe = func_list.findNode(fname);

    if (!fe) {
        // the location of the declaration, for the warning below (the variant is owned by the function afterwards)
        const QoreProgramLocation* decl_loc = !imported && v->getUserVariantBase()
            ? v->getUserVariantBase()->getUserSignature()->getParseLocation() : nullptr;
        bool is_pub = v->isModulePublic();
        QoreFunction* u = new QoreFunction(fname);
        u->addPendingVariant(vh.release());
        fe = func_list.add(u, this);
        if (is_pub) {
            markMayHaveUserExports();
        }
        new_func = true;
        // qore#6034: a function that unqualified calls cannot reach, as the Qore namespace has one of its name
        // (the namespace of the declaration need not be attached to the root yet: the root of the Program is used)
        if (decl_loc) {
            if (RootQoreNamespace* root = getRootNS()) {
                root->rpriv->parseWarnShadowedByQoreFunction(decl_loc, fname, this, fe);
            }
        }
        return fe;
    }

    bool is_pub = v->isModulePublic();
    if (fe->getFunction()->addPendingVariant(vh.release())) {
        return nullptr;
    }
    if (is_pub) {
        markMayHaveUserExports();
    }
    return fe;
}

//! Recursively records the binary module's canonical name on every builtin namespace in \a ns (deduplicated via
//! addModuleName(); covers file-scope static QoreNamespace instances and modules loaded by path; qore#8708)
static void stamp_builtin_module_name(qore_ns_private& ns, const char* mod_name) {
    if (!mod_name || !*mod_name) {
        return;
    }
    if (ns.builtin) {
        ns.addModuleName(mod_name);
    }
    for (auto& i : ns.nsl.nsmap) {
        stamp_builtin_module_name(*qore_ns_private::get(*i.second), mod_name);
    }
}

//! Validates that incoming binary-module builtin namespace \a incoming can cleanly populate an existing
//! builtin-imported shell \a existing owned by \a mod_name without member or subnamespace collisions (qore#8708)
static bool validate_builtin_shell_merge(const qore_ns_private& existing, const qore_ns_private& incoming,
        const char* mod_name, QoreModuleContext& qmc) {
    bool ok = true;
    {
        ConstConstantListIterator cli(incoming.constant);
        while (cli.next()) {
            if (existing.constant.inList(cli.getName().c_str())) {
                qmc.error("duplicate constant %s::%s", existing.name.c_str(), cli.getName().c_str());
                ok = false;
            }
        }
    }
    {
        ConstClassListIterator cli(incoming.classList);
        while (cli.next()) {
            const char* cname = cli.getName();
            if (existing.classList.find(cname)) {
                qmc.error("duplicate class %s::%s", existing.name.c_str(), cname);
                ok = false;
            } else if (existing.hashDeclList.find(cname)) {
                qmc.error("class '%s' conflicts with existing hashdecl in namespace '%s::'", cname,
                    existing.name.c_str());
                ok = false;
            } else if (existing.enumList.find(cname)) {
                qmc.error("class '%s' conflicts with existing enum in namespace '%s::'", cname,
                    existing.name.c_str());
                ok = false;
            } else if (existing.nsl.find(cname)) {
                qmc.error("class '%s' conflicts with existing namespace in namespace '%s::'", cname,
                    existing.name.c_str());
                ok = false;
            } else if (existing.typedefMap.find(cname) != existing.typedefMap.end()) {
                qmc.error("class '%s' conflicts with existing typedef in namespace '%s::'", cname,
                    existing.name.c_str());
                ok = false;
            }
        }
    }
    {
        ConstHashDeclListIterator hli(incoming.hashDeclList);
        while (hli.next()) {
            const char* hname = hli.getName();
            if (existing.hashDeclList.find(hname)) {
                qmc.error("duplicate hashdecl %s::%s", existing.name.c_str(), hname);
                ok = false;
            } else if (existing.classList.find(hname)) {
                qmc.error("hashdecl '%s' conflicts with existing class in namespace '%s::'", hname,
                    existing.name.c_str());
                ok = false;
            } else if (existing.enumList.find(hname)) {
                qmc.error("hashdecl '%s' conflicts with existing enum in namespace '%s::'", hname,
                    existing.name.c_str());
                ok = false;
            } else if (existing.typedefMap.find(hname) != existing.typedefMap.end()) {
                qmc.error("hashdecl '%s' conflicts with existing typedef in namespace '%s::'", hname,
                    existing.name.c_str());
                ok = false;
            }
        }
    }
    {
        ConstEnumListIterator eli(incoming.enumList);
        while (eli.next()) {
            const char* ename = eli.getName();
            if (existing.enumList.find(ename)) {
                qmc.error("duplicate enum %s::%s", existing.name.c_str(), ename);
                ok = false;
            } else if (existing.classList.find(ename)) {
                qmc.error("enum '%s' conflicts with existing class in namespace '%s::'", ename,
                    existing.name.c_str());
                ok = false;
            } else if (existing.hashDeclList.find(ename)) {
                qmc.error("enum '%s' conflicts with existing hashdecl in namespace '%s::'", ename,
                    existing.name.c_str());
                ok = false;
            } else if (existing.typedefMap.find(ename) != existing.typedefMap.end()) {
                qmc.error("enum '%s' conflicts with existing typedef in namespace '%s::'", ename,
                    existing.name.c_str());
                ok = false;
            } else if (existing.nsl.find(ename)) {
                qmc.error("enum '%s' conflicts with existing namespace in namespace '%s::'", ename,
                    existing.name.c_str());
                ok = false;
            }
        }
    }
    for (const auto& i : incoming.func_list) {
        if (existing.func_list.findNode(i.first)) {
            qmc.error("duplicate function %s::%s()", existing.name.c_str(), i.first);
            ok = false;
        }
    }
    for (const auto& i : incoming.typedefMap) {
        if (existing.typedefMap.find(i.first) != existing.typedefMap.end()) {
            qmc.error("duplicate typedef %s::%s", existing.name.c_str(), i.first.c_str());
            ok = false;
        } else if (existing.classList.find(i.first.c_str())) {
            qmc.error("typedef '%s' conflicts with existing class in namespace '%s::'", i.first.c_str(),
                existing.name.c_str());
            ok = false;
        } else if (existing.hashDeclList.find(i.first.c_str())) {
            qmc.error("typedef '%s' conflicts with existing hashdecl in namespace '%s::'", i.first.c_str(),
                existing.name.c_str());
            ok = false;
        } else if (existing.enumList.find(i.first.c_str())) {
            qmc.error("typedef '%s' conflicts with existing enum in namespace '%s::'", i.first.c_str(),
                existing.name.c_str());
            ok = false;
        }
    }
    for (const auto& i : incoming.nsl.nsmap) {
        const char* sname = i.first.c_str();
        // Enum member namespaces are already validated by the enumList loop above
        if (incoming.enumList.find(sname)) {
            continue;
        }
        const qore_ns_private* inc_sub = qore_ns_private::get(*i.second);
        if (existing.classList.find(sname)) {
            std::string nspath;
            existing.getPath(nspath, true);
            qmc.error("A class with the same name as the namespace ('%s') already exists in '%s'", sname,
                nspath.c_str());
            ok = false;
            continue;
        }
        if (existing.enumList.find(sname)) {
            std::string nspath;
            existing.getPath(nspath, true);
            qmc.error("An enum with the same name as the namespace ('%s') already exists in '%s'", sname,
                nspath.c_str());
            ok = false;
            continue;
        }
        if (const QoreNamespace* ex_sub = existing.nsl.find(i.first)) {
            const qore_ns_private* ex_sub_priv = qore_ns_private::get(*ex_sub);
            bool sub_same_shell = inc_sub->builtin && ex_sub_priv->builtin && ex_sub_priv->imported
                && ex_sub_priv->isFromModule(mod_name);
            if (!sub_same_shell) {
                std::string nspath;
                existing.getPath(nspath, true);
                qmc.error("Namespace '%s' already exists in '%s'", sname, nspath.c_str());
                ok = false;
                continue;
            }
            if (!validate_builtin_shell_merge(*ex_sub_priv, *inc_sub, mod_name, qmc)) {
                ok = false;
            }
        }
    }
    return ok;
}

void qore_ns_private::addModuleNamespace(qore_ns_private* nns, QoreModuleContext& qmc) {
    // Ownership transfers to the pending commit only after validation succeeds.
    // A rejected namespace still owns copied module declarations and must be destroyed.
    std::unique_ptr<QoreNamespace> holder(nns->ns);
    if (classList.find(nns->name.c_str())) {
        std::string path;
        getPath(path, true);
        qmc.error("A class with the same name as the namespace ('%s') already exists in '%s'", nns->name.c_str(),
            path.c_str());
        return;
    }

    if (enumList.find(nns->name.c_str())) {
        std::string path;
        getPath(path, true);
        qmc.error("An enum with the same name as the namespace ('%s') already exists in '%s'", nns->name.c_str(),
            path.c_str());
        return;
    }

    if (QoreNamespace* existing = nsl.find(nns->name)) {
        // A user module that extended a binary module's builtin namespace may have been imported into this
        // Program before the binary module itself, creating a builtin+imported shell via
        // copyMergeCommittedNamespace() (qore#8708).  Allow the same binary module to assimilate its builtin
        // contents into that shell once every declaration and subnamespace is validated conflict-free; reject
        // collisions with user-declared namespaces, enum namespaces, or other binary modules' namespaces.
        bool is_same_builtin_shell = nns->builtin && existing->priv->builtin && existing->priv->imported
            && existing->priv->isFromModule(qmc.getName());
        if (!is_same_builtin_shell) {
            std::string path;
            getPath(path, true);
            qmc.error("Namespace '%s' already exists in '%s'", nns->name.c_str(), path.c_str());
            return;
        }
        if (!validate_builtin_shell_merge(*existing->priv, *nns, qmc.getName(), qmc)) {
            return;
        }
    }

    stamp_builtin_module_name(*nns, qmc.getName());
    qmc.mcnl.push_back(ModuleContextNamespaceCommit(this, nns));
    holder.release();
}

BuiltinFunctionVariantBase::~BuiltinFunctionVariantBase() {
    delete mortal_decl_refs;
}

void BuiltinFunctionVariantBase::refMortalDecls() {
    if (mortal_decl_refs) {
        // the references already taken are kept; a declaration is referenced once
        mortal_decl_refs->addMortal(signature.getReturnTypeInfo());
        for (unsigned i = 0, e = signature.numParams(); i < e; ++i) {
            mortal_decl_refs->addMortal(signature.getParamTypeInfo(i));
        }
        return;
    }
    std::unique_ptr<QoreTypeDeclRefs> refs(new QoreTypeDeclRefs);
    refs->addMortal(signature.getReturnTypeInfo());
    for (unsigned i = 0, e = signature.numParams(); i < e; ++i) {
        refs->addMortal(signature.getParamTypeInfo(i));
    }
    // installed only when complete, and only if the signature names a mortal declaration
    if (!refs->empty()) {
        mortal_decl_refs = refs.release();
    }
}

//! Returns the builtin function variant base of a variant, or nullptr
static BuiltinFunctionVariantBase* get_builtin_variant_base(const AbstractQoreFunctionVariant* v) {
    if (v->getCallType() != CT_BUILTIN) {
        return nullptr;
    }
    return dynamic_cast<BuiltinFunctionVariantBase*>(const_cast<AbstractQoreFunctionVariant*>(v));
}

void qore_root_ns_private::addRuntimeVariant(AbstractQoreFunctionVariant* v) {
    if (runtime_variant_set.count(v)) {
        return;
    }
    // grows geometrically: a reservation of one more element copied the vector for each variant added (qore#7608)
    runtime_variants.push_back(v);
    try {
        runtime_variant_set.insert(v);
    } catch (...) {
        // the variant is not recorded
        runtime_variants.pop_back();
        throw;
    }
    v->ref();

    // the variant is indexed by the declarations that it names that can still be marked (qore#7608)
    if (unmarked_index_incomplete) {
        return;
    }
    BuiltinFunctionVariantBase* bv = get_builtin_variant_base(v);
    if (!bv) {
        return;
    }
    try {
        type_vec_t types;
        QoreTypeDeclRefs::getUnmarkedDeclTypes(bv->signature.getReturnTypeInfo(), types);
        for (unsigned i = 0, e = bv->signature.numParams(); i < e; ++i) {
            QoreTypeDeclRefs::getUnmarkedDeclTypes(bv->signature.getParamTypeInfo(i), types);
        }
        for (const QoreTypeInfo* t : types) {
            std::vector<AbstractQoreFunctionVariant*>& vl = unmarked_decl_variants[t];
            // a declaration named twice by the variant is indexed once
            if (vl.empty() || vl.back() != v) {
                vl.push_back(v);
            }
        }
    } catch (...) {
        // the index is an optimization: every marking event refreshes every variant from now on, and the caller
        // refreshes the variant as for any other
        unmarked_index_incomplete = true;
    }
}

#ifdef DEBUG
//! the number of variants whose references a marking event refreshed (qore#7608)
static std::atomic<int64> dbg_runtime_variant_refreshes{0};

int64 qore_dbg_runtime_variant_refreshes() {
    return dbg_runtime_variant_refreshes.load(std::memory_order_relaxed);
}
#endif

//! Makes a variant of qore_root_ns_private::runtime_variants reference the mortal declarations that it names
static void refresh_runtime_variant(AbstractQoreFunctionVariant* v) {
    if (BuiltinFunctionVariantBase* bv = get_builtin_variant_base(v)) {
#ifdef DEBUG
        dbg_runtime_variant_refreshes.fetch_add(1, std::memory_order_relaxed);
#endif
        bv->refMortalDecls();
    }
}

void qore_root_ns_private::refRuntimeVariantDecls(size_t start) {
    for (size_t i = start, e = runtime_variants.size(); i < e; ++i) {
        refresh_runtime_variant(runtime_variants[i]);
    }
}

#ifdef DEBUG
//! makes the next completion of a marking event fail after the upgrade, as an allocation failure would
static std::atomic<bool> dbg_fail_runtime_refresh{false};

void qore_dbg_fail_next_runtime_refresh() {
    dbg_fail_runtime_refresh.store(true, std::memory_order_relaxed);
}
#endif

void qore_root_ns_private::takeRuntimeRefs(const std::vector<QoreTypeOwner*>& owners) {
    if (owners.empty()) {
        return;
    }
    // a builtin declaration became mortal: from now on, a builtin variant of a namespace that no Program owns can name
    // one (qore#7680)
    qore_set_runtime_mortal_decls_exist();
    if (qore_type_owner_take_runtime_refs(owners, this)) {
        return;
    }
    // recorded without an allocation; the completion of the marking event retries them, and if that fails, the next
    // one (retryPendingRuntimeRefs())
    addPendingRuntimeRefs(owners);
}

namespace {
//! Releases the references of the declarations that getTypeOwnerCachedDecls() returned, also if an exception is thrown
class QoreCachedDeclRefs {
public:
    std::vector<QoreTypeOwner*> owners;

    QoreCachedDeclRefs() = default;
    QoreCachedDeclRefs(const QoreCachedDeclRefs&) = delete;
    QoreCachedDeclRefs& operator=(const QoreCachedDeclRefs&) = delete;

    ~QoreCachedDeclRefs() {
        for (QoreTypeOwner* o : owners) {
            o->derefTypeOwner();
        }
    }
};
}

void qore_root_ns_private::retryPendingRuntimeRefs() {
    size_t count = pending_runtime_refs.load(std::memory_order_acquire);
    if (!count) {
        return;
    }
    std::vector<QoreTypeOwner*> all;
    getTypeOwners(all);
    // the instances of the generic hashdecls, which are in their caches, not in the namespaces
    QoreCachedDeclRefs cached;
    for (size_t i = 0, e = all.size(); i < e; ++i) {
        all[i]->getTypeOwnerCachedDecls(cached.owners);
    }
    std::vector<QoreTypeOwner*> pending;
    qore_type_owner_get_refs_pending(all, pending);
    qore_type_owner_get_refs_pending(cached.owners, pending);
    if (!qore_type_owner_take_runtime_refs(pending, this)) {
        throw std::bad_alloc();
    }
    // a declaration not found was freed with a namespace whose attach failed; one recorded since is kept
    pending_runtime_refs.fetch_sub(count, std::memory_order_acq_rel);
}

void qore_root_ns_private::completeRuntimeMarking(const type_vec_t& marked_types, size_t start, bool full) {
    // the references that an earlier event could not take (qore#7680)
    retryPendingRuntimeRefs();
    bool all = full || !marked_types.empty();
    if (all) {
        qore_upgrade_program_local_derived_types(marked_types, full);
    }
#ifdef DEBUG
    if (dbg_fail_runtime_refresh.exchange(false, std::memory_order_relaxed)) {
        throw std::bad_alloc();
    }
#endif
    if (full || unmarked_index_incomplete) {
        refRuntimeVariantDecls(0);
    } else {
        // the variants added by the event, and those added before that name a declaration that it marked; a variant
        // that names no declaration marked now references what it named when it was refreshed last (qore#7608)
        refRuntimeVariantDecls(start);
        for (const QoreTypeInfo* t : marked_types) {
            auto i = unmarked_decl_variants.find(t);
            if (i == unmarked_decl_variants.end()) {
                continue;
            }
            for (AbstractQoreFunctionVariant* v : i->second) {
                refresh_runtime_variant(v);
            }
        }
        // the declarations marked are mortal now: they are not marked again
        for (const QoreTypeInfo* t : marked_types) {
            unmarked_decl_variants.erase(t);
        }
    }
    runtime_refresh_pending = false;
}

void qore_root_ns_private::releaseRuntimeVariants() {
    for (AbstractQoreFunctionVariant* v : runtime_variants) {
        v->deref();
    }
    runtime_variants.clear();
    runtime_variant_set.clear();
    unmarked_decl_variants.clear();
}

//! Returns true if the function has a variant with the parameter types of \a v, which QoreFunction::addBuiltinVariant()
//! frees as a duplicate (qore#7588)
static bool function_has_signature(const QoreFunction& f, const AbstractQoreFunctionVariant& v) {
    const AbstractFunctionSignature* sig = const_cast<AbstractQoreFunctionVariant&>(v).getSignature();
    QoreFunctionIterator fi(f);
    while (fi.next()) {
        const AbstractFunctionSignature* vs = const_cast<AbstractQoreFunctionVariant*>(fi.getVariant())->getSignature();
        unsigned tp = vs->numParams();
        if (tp != sig->numParams()) {
            continue;
        }
        bool different = false;
        for (unsigned pi = 0; pi < tp; ++pi) {
            if (vs->getParamTypeInfo(pi) != sig->getParamTypeInfo(pi)) {
                different = true;
                break;
            }
        }
        if (!different) {
            return true;
        }
    }
    return false;
}

//! Returns true if the function has the variant
static bool function_has_variant(const QoreFunction& f, const AbstractQoreFunctionVariant* v) {
    QoreFunctionIterator fi(f);
    while (fi.next()) {
        if (fi.getVariant() == v) {
            return true;
        }
    }
    return false;
}

//! Visits a namespace tree with the namespaces kept by qore_ns_private::runtimeAssimilate() (qore#7530, qore#7540)
template <typename F>
static void visit_namespace_tree(qore_ns_private& tree, F visit) {
    QorePrivateNamespaceIterator qpni(&tree);
    while (qpni.next()) {
        qore_ns_private* ns = qpni.get();
        visit(*ns);
        for (QoreNamespace* rns : ns->retained_ns) {
            visit_namespace_tree(*qore_ns_private::get(*rns), visit);
        }
    }
}

//! Clears the namespace of the classes, hashdecls and enums declared in the namespace tree \a ns, including the
//! namespaces that it retains; allocates nothing, as it is called by a destructor (see
//! qore_root_ns_private::clearClassNamespaces())
static void clear_class_namespaces(qore_ns_private& ns) {
    ns.classList.namespaceDeleted(&ns);
    // and those of its hashdecls and enums, which other threads read under their locks too (qore#8591)
    ns.hashDeclList.namespaceDeleted(&ns);
    ns.enumList.namespaceDeleted(&ns);
    for (QoreNamespace* rns : ns.retained_ns) {
        clear_class_namespaces(*qore_ns_private::get(*rns));
    }
    for (auto& i : ns.nsl.nsmap) {
        clear_class_namespaces(*qore_ns_private::get(*i.second));
    }
}

void qore_root_ns_private::clearClassNamespaces() {
    clear_class_namespaces(*this);
}

qore_ns_private* QoreNamespaceEntry::enterDeclNamespace(std::mutex& m,
        const std::atomic<qore_ns_private*>& decl_ns, [[maybe_unused]] const char* name) {
    // the entry holds nothing yet (it is released before a retry)
    assert(!state);
    while (true) {
        qore_ns_private* n;
        QoreRuntimeNamespaceLock* l;
        {
            // the namespace and the Program that owns it, read together under the lock of the declaration, which the
            // root namespace takes to clear the namespace before it is destroyed: the runtime namespace lock of the
            // root is referenced while the declaration has the namespace (see QoreRuntimeNamespaceLock)
            std::lock_guard<std::mutex> al(m);
            n = decl_ns.load(std::memory_order_relaxed);
            if (!n) {
                return nullptr;
            }
            const qore_root_ns_private* root = n->getRoot();
            // no Program destroys a namespace that no Program owns
            if (!root || !root->pgm) {
                return n;
            }
            // a thread unknown to Qore can neither be in the Program nor take the runtime namespace lock; tested before
            // the current Program, which only a thread known to Qore has
            if (!is_valid_qore_thread()) {
                return nullptr;
            }
            // a Program destroys its namespaces only once no thread is in it
            if (root->pgm == ::getProgram()) {
                return n;
            }
            l = root->runtime_ns_lock;
            l->ref();
        }
        // released by the entry, also if this fails
        state = reinterpret_cast<uintptr_t>(l) | REFERENCED;
#ifdef DEBUG
        // the lock is referenced and its read lock is taken next (qore#8591)
        qore_decl_path_test_hook(name, 15);
#endif
        // the read lock, which waits for a writer of the runtime namespace, as for a reader in the Program; the root
        // namespace waits for it before it is destroyed
        if (qore_root_ns_private::runtimeNamespaceReadLock(l)) {
            state |= LOCKED;
#ifdef DEBUG
            // the read lock is held (qore#8591)
            qore_decl_path_test_hook(name, 16);
#endif
        }
        if (l->dead) {
            // the root namespace has been destroyed: its namespaces with it
            release();
            return nullptr;
        }
        // the namespace is used under the read lock if it is still that of the declaration: a declaration moved to
        // another namespace meanwhile is looked up again
        {
            std::lock_guard<std::mutex> al(m);
            if (decl_ns.load(std::memory_order_relaxed) == n) {
                return n;
            }
        }
        release();
    }
}

void QoreRuntimeNamespaceLock::fixupAfterFork(int tid) noexcept {
    qore_rwlock_ops(rwl).reinitAfterFork();
    if (tid >= 0 && writer_tid.load(std::memory_order_relaxed) == tid) {
        assert(writer_depth > 0);
        [[maybe_unused]] int rc = rwl.wrlock();
        assert(!rc);
    } else {
        writer_tid.store(-1, std::memory_order_relaxed);
        writer_depth = 0;
    }
}

void qore_root_ns_private::fixupAfterFork(int tid) noexcept {
#ifdef DEBUG
    // no read-lock scope (RuntimeNamespaceReadLocker, QoreNamespaceEntry, RuntimeNamespaceMergeLocker) calls user
    // code or fork(), so the forking thread cannot hold a runtime namespace read lock across fork()
    assert(!threadHoldsRuntimeNamespaceReadLock());
#endif
    runtime_ns_lock->fixupAfterFork(tid);
}

#ifdef DEBUG
//! takes (\a lock true) or releases the runtime namespace write lock of the root namespace of \a pgm in the current
//! thread (qore#8155); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT void qore_dbg_program_runtime_ns_write_lock(QoreProgram* pgm, bool lock) {
    qore_root_ns_private::get(*pgm->getRootNS())->dbgRuntimeNamespaceWriteLock(lock);
}
#endif

//! Adds the builtin variants of the functions of a namespace that were not added to a namespace that no Program owns
//! to the runtime variants of the root namespace (qore_root_ns_private::runtime_variants; qore#7540)
static void add_runtime_function_variants(qore_ns_private& ns, qore_root_ns_private& rns) {
    for (auto& i : ns.func_list) {
        // a function shared with a namespace that no Program owns has no variant of the Program
        if (i.second->isSharedUnowned()) {
            continue;
        }
        QoreFunctionIterator fi(*i.second->getFunction());
        while (fi.next()) {
            BuiltinFunctionVariantBase* bv = get_builtin_variant_base(fi.getVariant());
            if (bv && !bv->isSharedOrigin()) {
                rns.addRuntimeVariant(const_cast<AbstractQoreFunctionVariant*>(fi.getVariant()));
            }
        }
    }
}

bool qore_ns_private::ownedByProgram() const {
    if (module_owned) {
        return false;
    }
    // a namespace of a module, or one attached to the static system namespace, has no Program
    for (const qore_ns_private* n = this; n; n = n->parent) {
        if (n->module_owned) {
            return false;
        }
    }
    return getProgram() != nullptr;
}

void qore_ns_private::markProgramLocal(qore_ns_private& tree) const {
    if (tree.module_owned || !ownedByProgram()) {
        return;
    }
    qore_root_ns_private* rns = const_cast<qore_root_ns_private*>(getRoot());
    assert(rns);
    // an event that does not complete (an allocation failed) is completed by the next one
    bool full = rns->beginRuntimeMarking();
    type_vec_t marked_types;
    // the declarations marked, which take their references to the module declarations that they name now
    std::vector<QoreTypeOwner*> marked_owners;
    size_t old_variants = rns->runtime_variants.size();
    visit_namespace_tree(tree, [&](qore_ns_private& ns) {
        {
            ClassListIterator cli(ns.classList);
            while (cli.next()) {
                qore_class_private* cp = qore_class_private::get(*cli.get());
                // a copy of the class of a module shares its private data, whose namespace is the module's
                if (cp->getDeclaringNamespace() == &ns) {
                    cp->setProgramLocal(marked_types, marked_owners);
                }
            }
        }
        {
            HashDeclListIterator hli(ns.hashDeclList);
            while (hli.next()) {
                typed_hash_decl_private::get(*hli.get())->setProgramLocal(marked_types, marked_owners);
            }
        }
        {
            EnumListIterator eli(ns.enumList);
            while (eli.next()) {
                qore_enum_decl_private::get(*eli.get())->setProgramLocal(marked_types, marked_owners);
            }
        }
        // the variants of the functions of the tree that the Program owns
        add_runtime_function_variants(ns, *rns);
    });
    // the parameterized class types that the module made from the declarations before they were marked are upgraded,
    // and every variant of the Program references the mortal declarations that it names, also a variant added before a
    // declaration that it names was marked; when no declaration was marked, only the variants added now can name one
    // that they do not reference yet
    // a declaration of a Program references the binary module declarations that it names from its first batch, which
    // a declaration marked now has only at its Program's teardown, possibly after the module is deleted (qore#7540);
    // taken before the rest of the event, which can fail and is then completed by the next one; the declarations of
    // other Programs that they name are referenced with them (qore#7680)
    rns->takeRuntimeRefs(marked_owners);
    rns->completeRuntimeMarking(marked_types, old_variants, full);
}

void qore_ns_private::addCommitNamespaceIntern(qore_ns_private* nns) {
    assert(!classList.find(nns->name.c_str()));

    // the declarations of a tree that a binary module adds to a Program's namespace are owned by that Program: they are
    // marked before the tree is published (qore#7540)
    markProgramLocal(*nns);

    nns = nsl.runtimeAdd(nns->ns, this);

    assert(nns->parent == this);

    // the declarations in the tree refresh their owner/path/visibility now that the tree is attached (qore#8155,
    // qore#8784)
    visit_namespace_tree(*nns, [](qore_ns_private& ns) {
        ClassListIterator cli(ns.classList);
        while (cli.next()) {
            qore_class_private* cp = qore_class_private::get(*cli.get());
            if (cp->getDeclaringNamespace() == &ns) {
                cp->namespaceOwnerChanged();
            }
        }
        HashDeclListIterator hli(ns.hashDeclList);
        while (hli.next()) {
            typed_hash_decl_private* hdp = typed_hash_decl_private::get(*hli.get());
            if (hdp->getNamespace() == &ns) {
                hdp->refreshNamespaceInfo(&ns);
            }
        }
        EnumListIterator eli(ns.enumList);
        while (eli.next()) {
            qore_enum_decl_private* edp = qore_enum_decl_private::get(*eli.get());
            if (edp->getNamespace() == &ns) {
                edp->refreshNamespaceInfo(&ns);
            }
        }
    });

    // see if namespace is attached to the root
    qore_root_ns_private* rns = getRoot();
    if (!rns)
        return;

    // rebuild indexes for objects in new namespace tree
    QorePrivateNamespaceIterator qpni(nns);
    while (qpni.next())
        rns->rebuildIndexes(qpni.get());
}

void qore_ns_private::addNamespace(qore_ns_private* nns) {
    assert(nns != this);
    // set parent namespace unconditionally
    nns->parent = this;
    // the namespace is at the location of its parent now, also if it was created with a short path (qore#8785)
    nns->updatePathRecursive();

    QoreModuleContext* qmc = get_module_context();

    // a tree added to the tree of a root namespace gives the namespaces that its namespaces are copies of (the
    // namespaces that a binary module created, which its builtin classes refer to) their locations (qore#8665)
    if (getRoot()) {
        std::string err;
        if (nns->claimLocations(err)) {
            if (qmc) {
                // the namespace is not added: a module whose namespace initialization adds copies of one namespace
                // at two locations cannot be loaded
                std::unique_ptr<QoreNamespace> holder(nns->ns);
                qmc->error("%s", err.c_str());
                return;
            }
            // outside a module's namespace initialization there is no sink for the error: the namespace is added,
            // and the namespace that it is a copy of keeps its first location
            // a caller that does this is a bug: it trips in Debug builds (and so in CI) (qore#8665)
            assert(!"a copy of a namespace is added at a second location outside a module's namespace initialization");
        }
        // update type-info paths of hashdecls and enums in the newly attached tree (qore#8847)
        nns->updateDeclLocationPathsRecursive();
    }

    if (qmc) {
        addModuleNamespace(nns, *qmc);
    } else {
        addCommitNamespaceIntern(nns);
    }
}

namespace {
//! serializes the setting of namespace locations (qore#8665)
/** A leaf lock: taken in qore_ns_private::setLocation() (from qore_ns_private::addNamespace(), under the runtime
    namespace write lock of the Program that the namespace is added to, if any), which takes no other lock while
    holding it; readers of a location do not take it (qore_ns_private::getPathString())

    Never destroyed: namespaces can be added by code that runs at exit, after the destruction of objects at namespace
    scope (qore#8450)
*/
QoreNeverDestroyed<std::mutex> ns_location_lock_storage;
std::mutex& ns_location_lock = ns_location_lock_storage.value;
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkStdMutex> ns_location_fork_handler(ns_location_lock, QFLR_NAMESPACE_LOCATION,
    "namespace_locations");
}

//! Returns the error of a copy of a namespace at \a loc whose namespace has the location \a cur (qore#8665)
static void ns_location_error(const std::string& path, const std::string& loc, const std::string& cur,
        std::string& err) {
    err = "cannot add a copy of namespace '";
    err += path;
    err += "' at '";
    err += loc;
    err += "': the namespace that it is a copy of is at '";
    err += cur;
    err += "'; a namespace that a module creates can be added to Programs at one location only";
}

int qore_ns_private::setLocation(const std::string& loc, std::string& err) const {
    assert(!root);
    assert(loc.rfind("::", 0) == 0);
    // the location of a namespace is set once, by the first copy added to a Program: the copies added to the other
    // Programs only compare it, without the lock
    if (const std::string* cur = location.load(std::memory_order_acquire)) {
        if (*cur == loc) {
            return 0;
        }
        ns_location_error(path, loc, *cur, err);
        return -1;
    }
    // made before the lock is taken: an allocation that fails leaves the namespace without a location
    std::unique_ptr<std::string> nloc(new std::string(loc));
    {
        std::lock_guard<std::mutex> lck(ns_location_lock);
        // another thread can have set it since it was read above
        if (const std::string* cur = location.load(std::memory_order_relaxed)) {
            if (*cur == loc) {
                return 0;
            }
            ns_location_error(path, loc, *cur, err);
            return -1;
        }
        // update the hashdecl and enum type-info paths before publishing location (lock-free, qore#8847)
        updateDeclLocationPaths(loc);
        // published once complete: readers load it with acquire semantics
        location.store(nloc.release(), std::memory_order_release);
    }
    return 0;
}

void qore_ns_private::updateDeclLocationPaths(const std::string& loc) const {
    ConstHashDeclListIterator hli(hashDeclList);
    while (hli.next()) {
        typed_hash_decl_private* hdp = typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hli.get()));
        hdp->setLocationPath(loc);
        hdp->refreshNamespaceInfo(this);
    }
    ConstEnumListIterator eli(enumList);
    while (eli.next()) {
        qore_enum_decl_private* edp = qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(eli.get()));
        edp->setLocationPath(loc);
        edp->refreshNamespaceInfo(this);
    }
    ConstClassListIterator cli(classList);
    while (cli.next()) {
        qore_class_private* cp = qore_class_private::get(*const_cast<QoreClass*>(cli.get()));
        if (cp->getDeclaringNamespace() == this) {
            cp->namespaceOwnerChanged();
        }
    }
}

void qore_ns_private::updateDeclLocationPathsRecursive() const {
    const std::string& loc = getPathString();
    updateDeclLocationPaths(loc);
    for (auto& i : nsl.nsmap) {
        i.second->priv->updateDeclLocationPathsRecursive();
    }
}

int qore_ns_private::claimLocations(std::string& err) const {
    // a namespace that is in the tree of a root namespace itself has its location there
    if (copied_from && !copied_from->root && !copied_from->getRoot() && copied_from->setLocation(path, err)) {
        return -1;
    }
    for (auto& i : nsl.nsmap) {
        if (i.second->priv->claimLocations(err)) {
            return -1;
        }
    }
    return 0;
}

void qore_ns_private::updateDepthRecursive(unsigned ndepth) {
    //printd(5, "qore_ns_private::updateDepthRecursive(ndepth: %d) this: %p '%s' curr depth: %d\n", ndepth, this,
    //    name.c_str(), depth);
    assert(depth <= ndepth);
    assert(!ndepth || !name.empty());

    if (depth < ndepth) {
        depth = ndepth;

        for (nsmap_t::iterator i = nsl.nsmap.begin(), e = nsl.nsmap.end(); i != e; ++i)
            i->second->priv->updateDepthRecursive(ndepth + 1);
    }
}

void qore_ns_private::updatePathRecursive() {
    assert(parent);
    assert(!root);
    std::string npath = parent->path;
    // the root namespace's path is "::"
    if (!parent->root) {
        npath.append("::");
    }
    npath.append(name);
    if (npath != path) {
        path = std::move(npath);
    }
    assert(path.rfind("::", 0) == 0);
    assert(path.rfind("::::", 0) == std::string::npos);

    for (auto& i : nsl.nsmap) {
        assert(i.second->priv->parent == this);
        i.second->priv->updatePathRecursive();
    }
}

void qore_ns_private::addBuiltinModuleVariant(const char* fname, AbstractQoreFunctionVariant* v,
        QoreModuleContext& qmc) {
    SimpleRefHolder<AbstractQoreFunctionVariant> vh(v);

    // a variant for a namespace that no Program owns is checked when it is added, as addBuiltinVariantIntern() does
    // when it is committed, so that the module that adds it gets the exception (qore#7680)
    if (qore_runtime_mortal_decls_exist() && !ownedByProgram() && (getRoot() || module_owned)) {
        if (BuiltinFunctionVariantBase* bv = get_builtin_variant_base(v)) {
            checkSharedVariant(fname, *bv);
        }
    }

    FunctionEntry* fe = func_list.findNode(fname);

    if (fe)
        qmc.error("function '%s()' has already been declared in namespace '%s'", fname, name.c_str());
    else
        qmc.mcfl.push_back(ModuleContextFunctionCommit(this, fname, vh.release()));
}

void qore_ns_private::addBuiltinVariant(const char* fname, AbstractQoreFunctionVariant* v) {
    QoreModuleContext* qmc = get_module_context();
    if (qmc)
        addBuiltinModuleVariant(fname, v, *qmc);
    else
        addBuiltinVariantIntern(fname, v);
}

void qore_ns_private::checkSharedVariant(const char* fname, const BuiltinFunctionVariantBase& bv) const {
    std::string name;
    bool found = QoreTypeDeclRefs::getMortalDeclName(bv.signature.getReturnTypeInfo(), name);
    for (unsigned i = 0, e = bv.signature.numParams(); !found && i < e; ++i) {
        found = QoreTypeDeclRefs::getMortalDeclName(bv.signature.getParamTypeInfo(i), name);
    }
    if (!found) {
        return;
    }
#ifdef DEBUG
    qore_dbg_count_refused_shared_variant();
#endif
    std::string path;
    getPath(path);
    throw QoreStandardException("RUNTIME-DECLARATION-ERROR", "cannot add a variant of builtin function %s::%s() "
        "that names '%s', a declaration that a binary module added to a Program at run time, to a namespace that no "
        "Program owns: the declaration is freed with its Program; add the "
        "variant to that Program's own namespace", path.c_str(), fname, name.c_str());
}

void qore_ns_private::addBuiltinVariantIntern(const char* fname, AbstractQoreFunctionVariant* v) {
    SimpleRefHolder<AbstractQoreFunctionVariant> vh(v);

    FunctionEntry* fe = func_list.findNode(fname);

    // a variant added to a function of a namespace that a Program owns, which the namespace shares with a namespace
    // that no Program owns (its copy of the static system namespace or of a module's), is the Program's: the entry
    // gets its own copy of the function first (copy on write), as adding it to the shared function would add it to
    // every namespace that shares it and keep what it names in the static namespace (qore#7588)
    // the same applies to a function that the namespace shares with a child Program's or a parent Program's; a
    // variant with the signature of one that the function has, which the function frees, gets no copy
    bool owned = ownedByProgram();
    if (fe && owned && fe->sharesFunction() && !function_has_signature(*fe->getFunction(), *v)) {
        // the copy takes every variant of the function and keeps it injected if it is; replaceFunction() does not throw
        QoreFunction* f = fe->getFunction();
        fe->replaceFunction(new QoreFunction(*f, QoreParseOptions(), true, f->injected(), true));
    }

    // a variant added to a namespace that a Program owns references the mortal declarations that it names, also those
    // marked later (qore#7540); one added to a namespace that no Program owns is shared by the Programs: it must not
    // name a mortal declaration, which it would have to keep until library cleanup or until its module is deleted, as
    // any Program can call it; it is refused (qore#7680)
    BuiltinFunctionVariantBase* bv = get_builtin_variant_base(v);
    bool runtime_variant = false;
    if (bv) {
        if (owned) {
            runtime_variant = !bv->isSharedOrigin();
        } else if (getRoot() || module_owned) {
            bv->setSharedOrigin();
            // before the variant is added, so that nothing is changed; no builtin declaration can be mortal before one
            // was marked
            if (qore_runtime_mortal_decls_exist()) {
                checkSharedVariant(fname, *bv);
            }
        }
    }

    // the function frees a variant whose signature it already has (QoreFunction::addBuiltinVariant()): a reference of
    // our own keeps it while we find out whether the function kept it
    SimpleRefHolder<AbstractQoreFunctionVariant> keep(runtime_variant ? v->ref() : nullptr);

    bool new_function = !fe;
    if (fe) {
        fe->getFunction()->addBuiltinVariant(vh.release());
    } else {
        QoreFunction* u = new QoreFunction(fname);
        u->addBuiltinVariant(vh.release());
        fe = func_list.add(u, this);
    }

    if (runtime_variant && function_has_variant(*fe->getFunction(), v)) {
        qore_root_ns_private* rns = getRoot();
        rns->addRuntimeVariant(v);
        bv->refMortalDecls();
        // a marking event that did not complete is completed now
        rns->completePendingRuntimeMarking();
    }

    if (!new_function) {
        return;
    }

    // add to root function map if attached
    qore_root_ns_private* rns = getRoot();
    if (!rns) {
        return;
    }

    assert(fe->getNamespace() == this);
    rns->fmap.update(fe->getName(), fe);
}

void QoreNamespaceList::deleteAll() {
    for (auto& i : nsmap) {
        delete i.second;
    }
    nsmap.clear();
}

bool QoreNamespaceList::addGlobalVars(qore_root_ns_private& rns) {
    bool ok = true;
    for (auto& i : nsmap) {
        if (!i.second->priv->addGlobalVars(rns) && ok) {
            ok = false;
        }
    }
    return ok;
}

void QoreNamespaceList::parseAssimilate(QoreNamespaceList& n, qore_ns_private* parent,
        std::vector<std::string>* pending_names) {
    for (auto& i : n.nsmap) {
        nsmap_t::iterator ni = nsmap.find(i.first);
        if (ni != nsmap.end()) {
            ni->second->priv->parseAssimilate(i.second);
        } else {
            nsmap[i.first] = i.second;
            i.second->priv->parent = parent;
            assert(parent || i.second->priv->root);
            i.second->priv->updateDepthRecursive((parent ? parent->depth : 0) + 1);
            if (parent) {
                i.second->priv->updatePathRecursive();
            }
            if (parent && ((!i.second->priv->builtin && !i.second->priv->imported)
                    || i.second->priv->may_have_user_exports)) {
                parent->markMayHaveUserExports();
            }
            // track the new namespace name for rollback support
            if (pending_names) {
                pending_names->push_back(i.first);
            }
        }
    }
    n.nsmap.clear();
}

#ifdef DEBUG
//! Asserts that a runtime write to a namespace attached to a root namespace holds the root's write lock
/** Other threads read such a namespace under the root's read lock: runtime lookups, and imports that copy a module
    Program's namespace into another Program.  An unlocked insert can be seen half done, with no namespace yet in
    the new map entry.
*/
static void assert_runtime_namespace_write(qore_ns_private* ns) {
    if (ns) {
        const qore_root_ns_private* rns = ns->getRoot();
        assert(!rns || rns->runtimeNamespaceWriteLockHeld());
    }
}
#endif

void QoreNamespaceList::runtimeAssimilate(QoreNamespaceList& n, qore_ns_private* parent) {
#ifdef DEBUG
    assert_runtime_namespace_write(parent);
#endif
    for (auto& i : n.nsmap) {
        nsmap_t::iterator ni = nsmap.find(i.first);
        if (ni != nsmap.end()) {
            ni->second->priv->runtimeAssimilate(i.second);
        } else {
            nsmap[i.first] = i.second;
            i.second->priv->parent = parent;
            assert(parent || i.second->priv->root);
            i.second->priv->updateDepthRecursive((parent ? parent->depth : 0) + 1);
            if (parent) {
                i.second->priv->updatePathRecursive();
            }
            if (parent && ((!i.second->priv->builtin && !i.second->priv->imported)
                    || i.second->priv->may_have_user_exports)) {
                parent->markMayHaveUserExports();
            }
        }
    }
    n.nsmap.clear();
}

void QoreNamespaceList::reset() {
    deleteAll();
}

void QoreNamespaceList::parseRemove(const char* name, ExceptionSink* xsink) {
    nsmap_t::iterator i = nsmap.find(name);
    if (i != nsmap.end()) {
        // Reset the namespace contents first
        i->second->priv->parseReset(xsink);
        // Then delete the namespace
        delete i->second;
        nsmap.erase(i);
    }
}

qore_ns_private* QoreNamespaceList::parseAdd(QoreNamespace* ns, qore_ns_private* parent) {
    // if namespace is already registered, then assimilate
    QoreNamespace* ons;
    if ((ons = find(ns->priv->name.c_str()))) {
        //printd(5, "QoreNamespaceList::add() this: %p ns: %p (%s) assimilating with ons: %p (%s)\n", this, ns,
        //    ns->getName(), ons, ons->getName());
        ons->priv->parseAssimilate(ns);
        return ons->priv;
    }
    nsmap[ns->priv->name] = ns;
    ns->priv->parent = parent;
    assert(!ns->priv->root || !parent);
    ns->priv->updateDepthRecursive(parent->depth + 1);
    ns->priv->updatePathRecursive();
    if ((!ns->priv->builtin && !ns->priv->imported) || ns->priv->may_have_user_exports) {
        parent->markMayHaveUserExports();
    }
    return ns->priv;
}

qore_ns_private* QoreNamespaceList::runtimeAdd(QoreNamespace* ns, qore_ns_private* parent) {
#ifdef DEBUG
    assert_runtime_namespace_write(parent);
#endif
    // if namespace is already registered, then assimilate
    QoreNamespace* ons;
    if ((ons = find(ns->priv->name.c_str()))) {
        //printd(5, "QoreNamespaceList::add() this: %p ns: %p (%s) assimilating with ons: %p (%s)\n", this, ns,
        //    ns->getName(), ons, ons->getName());
        ons->priv->runtimeAssimilate(ns);
        return ons->priv;
    }
    nsmap[ns->priv->name] = ns;
    ns->priv->parent = parent;
    assert(!ns->priv->root || !parent);
    ns->priv->updateDepthRecursive(parent->depth + 1);
    ns->priv->updatePathRecursive();
    if ((!ns->priv->builtin && !ns->priv->imported) || ns->priv->may_have_user_exports) {
        parent->markMayHaveUserExports();
    }
    return ns->priv;
}

void QoreNamespace::clear(ExceptionSink* xsink) {
    ConstantReleaseList l(xsink);
    priv->clearConstants(l);
    priv->clearData(xsink);
    priv->deleteData(xsink);
}

void qore_ns_set_module_owned(QoreNamespace& ns) {
    qore_ns_private::get(ns)->module_owned = true;
}

void QoreNamespace::purge(ExceptionSink* xsink) {
    // a namespace in a tree (a subnamespace or a root namespace) is indexed by its root, whose indexes would refer to
    // what is released here; only an unattached namespace, such as a module's namespace, can be purged
    if (priv->parent || priv->root) {
        assert(false);
        if (xsink) {
            xsink->raiseException("NAMESPACE-PURGE-ERROR", "cannot purge namespace '%s': it is attached to a "
                "namespace tree; only an unattached namespace can be purged",
                qore_msg_text(priv->path.c_str()).c_str());
        }
        return;
    }
    priv->purgeAll(xsink);
}

void qore_ns_private::purgeAll(ExceptionSink* xsink) {
    {
        // the values of the constants are released when the list goes out of scope, while the classes still exist,
        // and then their entries are deleted (qore#8590)
        ConstantReleaseList l(xsink);
        clearConstants(l);
        clearData(xsink);
        deleteData(xsink);
    }
    // the classes, hashdecls, enums and subnamespaces
    purge();
    for (auto& i : typedefMap) {
        delete i.second;
    }
    typedefMap.clear();
    class_handler = nullptr;
    assert(isReleased());
}

QoreNamespace* QoreNamespace::copy(const QoreParseOptions& po) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    //printd(5, "QoreNamespace::copy() this: %p po: %lld %s\n", this, po, priv->name.c_str());
    return new QoreNamespace(*this, po);
}

QoreNamespace* QoreNamespace::copy(int64 po) const {
    return copy(QoreParseOptions(po));
}

QoreNamespaceList::QoreNamespaceList(const QoreNamespaceList& old, const QoreParseOptions& po, const qore_ns_private& parent) {
    if ((po & PO_NO_API) == PO_NO_API) {
        return;
    }

    bool skip_builtin = (po & PO_NO_SYSTEM_API) == PO_NO_SYSTEM_API;
    bool skip_user = (po & PO_NO_USER_API) == PO_NO_USER_API;

    //printd(5, "QoreNamespaceList::QoreNamespaceList(old: %p) this: %p po: %lld size: %ld\n", &old, this, po,
    //    nsmap.size());
    // the destructor does not run if the constructor throws: the namespaces already copied, which the map holds as
    // raw pointers, are deleted here
    try {
        nsmap_t::iterator last = nsmap.begin();
        for (nsmap_t::const_iterator i = old.nsmap.begin(), e = old.nsmap.end(); i != e; ++i) {
            // issue #3504: do not copy namespaces if API should not be imported
            if ((!qore_ns_private::isPublic(*i->second) && !q_inherit_all_user_code)
                || (skip_builtin && i->second->priv->builtin)
                || (skip_user && !i->second->priv->builtin)) {
                continue;
            }
            // the namespace of the members of an enum (Enum::Member) is made like a namespace of a binary module, so
            // it is not skipped above as a user namespace; it goes with its user enum, which the enum list of the copy
            // has already left out when the user enums are not inherited (qore#8910); the namespace of a system enum
            // is left alone, as is a real namespace of a binary module that has the name of one of its enums
            if (const qore_ns_private* old_parent = i->second->priv->parent) {
                const QoreEnumDecl* old_enum = old_parent->enumList.find(i->first.c_str());
                if (old_enum && !old_enum->isSystem() && !parent.enumList.find(i->first.c_str())) {
                    continue;
                }
            }
            QORE_CLASS_COPY_FAULT_POINT();
            std::unique_ptr<QoreNamespace> ns(i->second->copy(po));
            ns->priv->parent = &parent;
            assert(!ns->priv->root);
            // do not assert() ns->priv->depth > 0 here; we may be in an unattached namespace tree

            // Drop empty stubs that originated from a module: when a parent
            // namespace tree is copied into a child Program under parse
            // options that strip user content (e.g. PO_NO_INHERIT_USER_CLASSES),
            // namespaces tagged with `from_module` can end up fully empty
            // after the copy.  Such empty stubs would otherwise shadow the
            // real module namespace later (e.g. during get_module_root_ns
            // probing) and cause Java/Kotlin compiles to resolve `qoremod.<X>`
            // to the empty stub instead of the loaded module.  PO_NO_INHERIT_*
            // controls *parent* inheritance — it must not impact namespaces
            // re-introduced by an explicit `%requires` in the child.
            if (i->second->priv->getModuleName() && ns->priv->isEmpty()) {
                continue;
            }

            // the map holds the namespace once it is inserted; one that cannot be inserted is deleted by the holder
            QORE_CLASS_COPY_FAULT_POINT();
            last = nsmap.insert(last, nsmap_t::value_type(i->first, ns.get()));
            ns.release();

            //printd(5, "QoreNamespaceList::QoreNamespaceList(old: %p) this: %p po: %lld copied '%s'\n", &old, this,
            //    po, i->second->getName());
        }
    } catch (...) {
        deleteAll();
        throw;
    }
}

void QoreNamespaceList::resolveExternalParentHashDeclsRecursive(qore_root_ns_private* root) {
    for (auto& i : nsmap) {
        i.second->priv->resolveExternalParentHashDeclsRecursive(root);
    }
}

int QoreNamespaceList::parseInitGlobalVars() {
    int err = 0;
    for (nsmap_t::iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i) {
        if (i->second->priv->parseInitGlobalVars() && !err) {
            err = -1;
        }
    }
    return err;
}

void QoreNamespaceList::clearConstants(ConstantReleaseList& l) {
    for (nsmap_t::iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i)
        i->second->priv->clearConstants(l);
}

void QoreNamespaceList::countClassConstantHolds(class_const_holds_t& holds) const {
    for (auto& i : nsmap) {
        i.second->priv->countClassConstantHolds(holds);
    }
}

void QoreNamespaceList::collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const {
    for (auto& i : nsmap) {
        i.second->priv->collectConstantValues(l, holds);
    }
}

void QoreNamespaceList::clearData(ExceptionSink* xsink) {
    // releasing a value can run a destructor, which can add namespaces to the list (ex: by loading a module), so the
    // iteration starts again when the list has changed (qore#9792); clearing a namespace again does nothing
    QoreTeardownIteration<nsmap_t> it(nsmap);
    while (it.next()) {
        it->second->priv->clearData(xsink);
    }
}

int QoreNamespaceList::parseInitEnums() {
    int err = 0;
    for (nsmap_t::iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i) {
        if (i->second->priv->parseInitEnums() && !err) {
            err = -1;
        }
    }
    return err;
}

//! Returns the namespaces for a walk, as namespaces can be added to the list meanwhile
static std::vector<QoreNamespace*> qore_namespaces_to_walk(const nsmap_t& nsmap) {
    std::vector<QoreNamespace*> rv;
    rv.reserve(nsmap.size());
    for (const auto& i : nsmap) {
        rv.push_back(i.second);
    }
    return rv;
}

int QoreNamespaceList::parseInitConstants() {
    int err = 0;
    for (QoreNamespace* ns : qore_namespaces_to_walk(nsmap)) {
        if (ns->priv->parseInitConstants() && !err) {
            err = -1;
        }
    }
    return err;
}

void QoreNamespaceList::deleteAllConstants(ExceptionSink* xsink) {
    for (nsmap_t::iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i)
        i->second->priv->constant.deleteAll(xsink);
}

int QoreNamespaceList::parseInitTypedefs() {
    int err = 0;
    for (auto& i : nsmap) {
        if (i.second->priv->parseInitTypedefs() && !err) {
            err = -1;
        }
    }
    return err;
}

int QoreNamespaceList::parseInit() {
    int err = 0;
    for (QoreNamespace* ns : qore_namespaces_to_walk(nsmap)) {
        if (ns->priv->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void QoreNamespaceList::parseResolveHierarchy() {
    for (auto& i : nsmap) {
        i.second->priv->parseResolveHierarchy();
    }
}

void QoreNamespaceList::parseResolveClassMembers() {
    for (auto& i : nsmap) {
        i.second->priv->parseResolveClassMembers ();
    }
}

void QoreNamespaceList::parseResolveAbstract() {
    for (auto& i : nsmap) {
        i.second->priv->parseResolveAbstract();
    }
}

void QoreNamespaceList::parseCommit() {
    for (auto& i : nsmap) {
        i.second->priv->parseCommit();
    }
}

void QoreNamespaceList::parseCommitRuntimeInit(ExceptionSink* xsink) {
    // an initializer can load a module, whose namespaces are then added to this list, which can change the order of
    // the map: the namespaces are listed first, as others would be left out otherwise.  Those that are added here are
    // not initialized here, as the module's commit has initialized them.  They are listed by name, as an initializer
    // can also roll back a parse that another one started (with PO_ALLOW_REPARSE), which removes its namespaces
    std::vector<std::string> l;
    l.reserve(nsmap.size());
    for (auto& i : nsmap) {
        l.push_back(i.first);
    }
    for (const std::string& name : l) {
        nsmap_t::iterator i = nsmap.find(name.c_str());
        if (i != nsmap.end()) {
            i->second->priv->parseCommitRuntimeInit(xsink);
        }
    }
}

void QoreNamespaceList::parseTake(const char* name, std::vector<QoreNamespace*>& removed) {
    nsmap_t::iterator i = nsmap.find(name);
    if (i != nsmap.end()) {
        removed.push_back(i->second);
        nsmap.erase(i);
    }
}

void QoreNamespaceList::parseRollback(QoreRollbackRemoval& removed) {
    for (auto& i : nsmap) {
        i.second->priv->parseRollback(removed);
    }
}

void QoreNamespaceList::parseReset(ExceptionSink* xsink) {
    for (auto& i : nsmap) {
        i.second->priv->parseReset(xsink);
    }
}

// public: only called during Qore initialization to setup
// system constant types directly in Qore system namespaces
// FIXME: change to addSystemConstant() to avoid confusion
void QoreNamespace::addConstant(const char* cname, QoreValue val) {
    return addConstant(cname, val, 0);
}

void QoreNamespace::addConstant(const char* cname, QoreValue val, const QoreTypeInfo* typeInfo) {
    // an object of a builtin constant is shared by every Program: no code can change its members (qore#6749)
    qore_object_mark_process_constant(val);
    // see if namespace is attached to the root
    qore_root_ns_private* rns = priv->getRoot();
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(rns);
    if (!rns) {
        priv->constant.add(cname, val, typeInfo);
        return;
    }

    rns->addConstant(*priv, cname, val, typeInfo);
}

void qore_ns_add_runtime_constant(QoreNamespace& ns, const char* ns_path, const char* name, QoreValue value,
        QoreValue compiled_define, int64 domain) {
    ns.addConstant(name, value);
    ConstantEntry* ce = qore_ns_private::get(ns)->constant.findEntry(name);
    assert(ce);
    std::string path(ns_path);
    path += "::";
    path += name;
    ce->setRuntimeDependent(std::move(path), compiled_define, domain);
}

QoreNamespace* QoreNamespace::findCreateNamespacePath(const char* nspath) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    NamedScope nscope(nspath);
    bool is_new = false;
    return priv->findCreateNamespacePath(nscope, false, false, is_new, 1);
}

QoreNamespace* QoreNamespace::findCreateNamespacePathAll(const char* nspath) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    NamedScope nscope(nspath);
    bool is_new = false;
    return priv->findCreateNamespacePath(nscope, false, false, is_new, 0);
}

QoreClass* qore_ns_private::runtimeImportClass(ExceptionSink* xsink, const QoreClass* c, QoreProgram* spgm,
        q_setpub_t set_pub, const char* new_name, bool inject, const qore_class_private* injectedClass,
        bool reexport) {
    if (checkImportClass(new_name ? new_name : c->getName(), xsink)) {
        return nullptr;
    }

    // the entry of the copy in the class list is allocated before the copy is made, so that the copy is published
    // without an allocation: the finished copy is in no container until it is (qore#7840)
    QoreClassList::reserved_t entry = classList.reserve();
    // allocated before the copy is made, so that the references of the copy below are taken without an allocation
    // that could fail after it is published
    std::vector<QoreTypeOwner*> owners;
    owners.reserve(1);
    // the parent classes of the copy are those of its source: the references to them are taken before the copy is made,
    // as nothing may fail afterwards, and given back if it cannot be made
    QoreClassParentRefsHolder parents(*qore_class_private::get(*c), false, xsink);
    QoreClass* nc = qore_class_private::makeImportClass(*c, spgm, new_name, inject, injectedClass, this, set_pub);
    // nothing below can fail until the copy is published
    qore_class_private* npriv = qore_class_private::get(*nc);
    // the copy keeps its source if it is a builtin class that a binary module added to another Program (qore#7680);
    // the reference is released with the copy
    {
        const qore_class_private* opriv = qore_class_private::get(*c);
        const qore_root_ns_private* rns = getRoot();
        // a class is imported at run time into the namespaces of a Program only (qore#9252)
        assert(rns && rns->pgm);
        // the namespace of the source class is not dereferenced, as the Program that owns it can destroy it in another
        // thread: one root namespace is that of one Program (qore#8155)
        const bool other_root = !opriv->hasNamespace() || opriv->getNamespaceProgram() != rns->pgm;
        npriv->refMortalImportSource(*opriv, other_root);
    }
    // checkImportClass() above found no class with the name, and the namespace cannot change meanwhile
    classList.addReserved(std::move(entry), nc, parents.take());
    if (qore_class_private::isUserPublic(*nc) && isExportedClass(*nc)) {
        markMayHaveUserExports();
    }
    // the import copy of a builtin class is mortal (qore#7540): it references the binary module declarations and the
    // declarations of other Programs that it names now, not at its Program's teardown (qore#7680)
    if (!npriv->type_owner.isTypeOwnerSystem() && npriv->sys) {
        if (qore_root_ns_private* rns = getRoot()) {
            owners.push_back(&npriv->type_owner);
            rns->takeRuntimeRefs(owners);
        }
    }

    // If the host opted in to re-export this import (or the source was already
    // marked re-export, e.g. for a transitive inheritance copy), tag the new
    // class so qore_program_private::inheritParseImports propagates it into
    // child Programs created for transitively-required modules.
    if (reexport) {
        qore_class_private::setReexport(*nc, true);
    }

    // the caller finishes adding the copy (QoreClassList::finishAdd()) when it has published it
    return nc;
}

TypedHashDecl* qore_ns_private::runtimeImportHashDecl(ExceptionSink* xsink, const TypedHashDecl* hd,
    QoreProgram* spgm, q_setpub_t set_pub, const char* new_name, bool reexport) {
    if (checkImportHashDecl(new_name ? new_name : hd->getName(), xsink)) {
        return nullptr;
    }

    TypedHashDecl* nhd = new TypedHashDecl(*hd);
    // issue #3518: must set namespace before adding hashdecl
    typed_hash_decl_private::get(*nhd)->setNamespace(this);
    if (new_name) {
        typed_hash_decl_private::get(*nhd)->setName(new_name);
    }
    if (set_pub == CSP_SETPUB) {
        if (!typed_hash_decl_private::get(*nhd)->isPublic()) {
            typed_hash_decl_private::get(*nhd)->setPublic();
        }
    } else if (set_pub == CSP_SETPRIV) {
        if (typed_hash_decl_private::get(*nhd)->isPublic()) {
            typed_hash_decl_private::get(*nhd)->setPrivate();
        }
    }
    // If the host opted in to re-export this import (or the source was already
    // marked re-export, e.g. for a transitive inheritance copy), tag the new
    // hashdecl so qore_program_private::inheritParseImports propagates it into
    // child Programs created for transitively-required modules.  The copy ctor
    // preserves old.reexport for chained imports; the explicit set here covers
    // the first import call from the host.
    if (reexport) {
        typed_hash_decl_private::get(*nhd)->setReexport(true);
    }
    hashDeclList.add(nhd);
    if (typed_hash_decl_private::get(*nhd)->isUserPublic()) {
        markMayHaveUserExports();
    }

    return nhd;
}

QoreNamespace* qore_ns_private::findCreateNamespacePath(const NamedScope& nscope, bool pub, bool user, bool& is_new,
        int ignore_end) {
    assert(!is_new);

    // get root ns to add to namespace map if attached
    qore_root_ns_private* rns = getRoot();

    // iterate through each level of the namespace path and find/create namespaces as needed
    QoreNamespace* nns = ns;
    for (unsigned i = 0; i < nscope.size() - ignore_end; ++i) {
        nns = nns->priv->findCreateNamespace(nscope[i], user, is_new, rns);
        if (pub)
            nns->priv->pub = true;
    }

    return nns;
}

QoreNamespace* qore_ns_private::findCreateNamespace(const char* nsn, bool user, bool& is_new,
        qore_root_ns_private* rns) {
    QoreNamespace* ns = nsl.find(nsn);
    if (!ns) {
        std::string new_path;
        getPath(new_path, false, true);
        new_path.append(nsn);
        ns = new QoreNamespace(new_path.c_str());
        if (user) {
            ns->priv->builtin = false;
        }
        ns = nsl.runtimeAdd(ns, this)->ns;
        is_new = true;
        // add to namespace map if attached
        if (rns)
            rns->rebuildIndexes(ns->priv);
    }
    return ns;
}

QoreNamespace* qore_ns_private::findCreateNamespacePath(const nslist_t& nsl, bool user, bool& is_new, bool pub) {
    assert(!nsl.empty());
    assert(!is_new);

    // get root ns to add to namespace map if attached
    qore_root_ns_private* rns = getRoot();

    //printd(5, "qore_ns_private::findCreateNamespacePath() this: %p nsv: %ld\n", this, nsv.size());

    // iterate through each level of the namespace path and find/create namespaces as needed.
    // When pub=true, mark each namespace along the path public — this lets %requires-merging
    // (qore_ns_private::scanMergeCommittedNamespace) descend into those namespaces and surface
    // public symbols inside them.  Without this, an import that creates a private parent
    // namespace effectively makes every public symbol inside it un-mergeable, regardless of
    // the symbol's own pub flag.
    QoreNamespace* nns = ns;
    for (nslist_t::const_iterator i = nsl.begin(), e = nsl.end(); i != e; ++i) {
        nns = nns->priv->findCreateNamespace((*i)->name.c_str(), user, is_new, rns);
        if (pub)
            nns->priv->pub = true;
    }

    return nns;
}

QoreClass* QoreNamespace::findLocalClass(const char* cname) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->classList.find(cname);
}

QoreClass* QoreNamespace::findLoadLocalClass(const char* cname) {
    return priv->findLoadClass(cname);
}

QoreNamespace* QoreNamespace::findLocalNamespace(const char* cname) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->nsl.find(cname);
}

const QoreNamespace* QoreNamespace::getParent() const {
    return priv->parent ? priv->parent->ns : nullptr;
}

void QoreNamespace::deleteData(ExceptionSink* xsink) {
    priv->deleteData(xsink);
}

void QoreNamespaceList::setVarsReleased() {
    for (auto& i : nsmap) {
        i.second->priv->setVarsReleased();
    }
}

void QoreNamespaceList::markSourceClosed(const QoreProgram* pgm) {
    for (auto& i : nsmap) {
        i.second->priv->markSourceClosed(pgm);
    }
}

void QoreNamespaceList::deleteData(ExceptionSink* xsink) {
    for (nsmap_t::iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i)
        i->second->priv->deleteData(xsink);
}

void QoreNamespaceList::getGlobalVars(QoreHashNode& h) const {
    for (nsmap_t::const_iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i)
        i->second->priv->getGlobalVars(h);
}

int QoreNamespaceList::getStaticVarValuesForCheck(QoreListNode& rv) const {
    for (nsmap_t::const_iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i) {
        if (i->second->priv->getStaticVarValuesForCheck(rv)) {
            return -1;
        }
    }
    return 0;
}

void QoreNamespaceList::getThreadVars(std::vector<std::pair<std::string, Var*>>& vars) const {
    for (nsmap_t::const_iterator i = nsmap.begin(), e = nsmap.end(); i != e; ++i) {
        i->second->priv->getThreadVars(vars);
    }
}

/*
static void showNSL(QoreNamespaceList* nsl) {
    printd(5, "showNSL() dumping %p\n", nsl);
    for (int i = 0; i < nsl.num_namespaces; i++)
        printd(5, "showNSL()  %d: %p %s (list: %p)\n", i, nsl.nslist[i], nsl.nslist[i]->name, nsl.nslist[i]->nsl);
}
*/

QoreHashNode* QoreNamespace::getConstantInfo() const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->constant.getInfo();
}

QoreHashNode* QoreNamespace::getClassInfo() const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->classList.getInfo();
}

// returns a hash of namespace information
QoreHashNode* QoreNamespace::getInfo() const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    h->setKeyValue("constants", getConstantInfo(), 0);
    h->setKeyValue("classes", getClassInfo(), 0);

    if (!priv->nsl.nsmap.empty()) {
        ReferenceHolder<QoreHashNode> nsh(new QoreHashNode(autoTypeInfo), nullptr);

        for (nsmap_t::iterator i = priv->nsl.nsmap.begin(), e = priv->nsl.nsmap.end(); i != e; ++i)
            nsh->setKeyValue(i->second->priv->name.c_str(), i->second->getInfo(), 0);

        h->setKeyValue("subnamespaces", nsh.release(), 0);
    }

    return h.release();
}

void QoreNamespace::addBuiltinVariant(const char* name, q_func_t f, int64 code_flags, int64 functional_domain, const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    va_list args;
    va_start(args, num_params);
    // a variant that is refused throws (qore#7680)
    try {
        priv->addBuiltinVariant<q_func_t, BuiltinFunctionValueVariant>(name, f, code_flags, functional_domain, returnTypeInfo, num_params, args);
    } catch (...) {
        va_end(args);
        throw;
    }
    va_end(args);
}

void QoreNamespace::addBuiltinVariant(void* ptr, const char* name, q_external_func_t f, int64 code_flags,
    int64 functional_domain, const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    qore_root_ns_private::OptionalRuntimeNamespaceWriteGuard runtime_ns_guard(priv->getRoot());
    va_list args;
    va_start(args, num_params);
    // a variant that is refused throws (qore#7680)
    try {
        priv->addBuiltinVariant<q_external_func_t, BuiltinFunctionExternalVariant>(ptr, name, f, code_flags,
            functional_domain, returnTypeInfo, num_params, args);
    } catch (...) {
        va_end(args);
        throw;
    }
    va_end(args);
}

const QoreExternalFunction* QoreNamespace::findLocalFunction(const char* name) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return reinterpret_cast<const QoreExternalFunction*>(priv->func_list.find(name, true));
}

const QoreExternalConstant* QoreNamespace::findLocalConstant(const char* name) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return reinterpret_cast<const QoreExternalConstant*>(priv->constant.findEntry(name));
}

const QoreExternalGlobalVar* QoreNamespace::findLocalGlobalVar(const char* name) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return reinterpret_cast<const QoreExternalGlobalVar*>(priv->var_list.runtimeFindVar(name));
}

const TypedHashDecl* QoreNamespace::findLocalTypedHash(const char* name) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->hashDeclList.find(name);
}

const QoreEnumDecl* QoreNamespace::findLocalEnum(const char* name) const {
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(priv->getRoot());
    return priv->enumList.find(name);
}

std::string QoreNamespace::getPath(bool anchored) const {
    std::string rv;
    priv->getPath(rv, anchored);
    return rv;
}

bool QoreNamespace::isModulePublic() const {
    return priv->pub;
}

bool QoreNamespace::isBuiltin() const {
    return priv->builtin;
}

bool QoreNamespace::isImported() const {
    return priv->imported;
}

bool QoreNamespace::isRoot() const {
    return priv->root;
}

QoreValue QoreNamespace::setKeyValue(const std::string& key, QoreValue val) {
    return priv->setKeyValue(key, val);
}

QoreValue QoreNamespace::setKeyValueIfNotSet(const std::string& key, QoreValue val) {
    return priv->setKeyValueIfNotSet(key, val);
}

bool QoreNamespace::setKeyValueIfNotSet(const std::string& key, const char* val) {
    return priv->setKeyValueIfNotSet(key, val);
}

QoreValue QoreNamespace::getReferencedKeyValue(const std::string& key) const {
    return priv->getReferencedKeyValue(key);
}

QoreValue QoreNamespace::getReferencedKeyValue(const char* key) const {
    return priv->getReferencedKeyValue(key);
}

RootQoreNamespace::RootQoreNamespace(qore_root_ns_private* p) : QoreNamespace(p), rpriv(p) {
    if (p) {
        p->rns = this;
    }
}

RootQoreNamespace::~RootQoreNamespace() {
    delete rpriv;
    // make sure priv is not deleted (again)
    priv = nullptr;
}

QoreProgram* RootQoreNamespace::getProgram() const {
    return rpriv->pgm;
}

QoreNamespace* RootQoreNamespace::rootGetQoreNamespace() const {
    return rpriv->qoreNS;
}

extern void preinitBreakpointClass();

//! Marks the classes, hashdecls (with the concrete declarations that they have made) and enums of a namespace of
//! the static system namespace and of its subnamespaces
/** The declarations of the static system namespace (Qore::) are freed with it, after every Program, while every
    other builtin declaration is a binary module's, whose namespace can be freed before a Program that names it
    (QoreTypeOwner::isTypeOwnerModule()); a binary module can create builtin declarations at any time (module-jni and
    module-python create classes when they are first needed), so they are told apart by ownership, not by the module
    context of their creation.  Called once the namespace has been built, before any other thread exists; the
    concrete declarations of its generic hashdecls made while it was built (such as KeyValueInfo<auto>) are marked
    with their generic, and those made afterwards copy the flag (qore#7533)
*/
static void mark_static_system_namespace_decls(QoreNamespace& ns) {
    qore_ns_private* nspriv = qore_ns_private::get(ns);
    {
        ClassListIterator i(nspriv->classList);
        while (i.next()) {
            qore_class_private::setNotModuleDecl(*i.get());
        }
    }
    {
        HashDeclListIterator i(nspriv->hashDeclList);
        while (i.next()) {
            // and the concrete declarations already made (qore#7533)
            typed_hash_decl_private::get(*i.get())->setNotModuleDecl();
        }
    }
    {
        EnumListIterator i(nspriv->enumList);
        while (i.next()) {
            qore_enum_decl_private::get(*i.get())->setNotModuleDecl();
        }
    }
    for (auto& i : nspriv->nsl.nsmap) {
        mark_static_system_namespace_decls(*i.second);
    }
}

// sets up the root namespace
StaticSystemNamespace::StaticSystemNamespace() : RootQoreNamespace(new qore_root_ns_private(this)) {
    // the library's own builtins run no foreign code: they enforce every restriction class (qore#7832)
    QoreModuleEnforcementDefaultHelper enforcement(QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS);
    // every write to a root namespace holds its runtime namespace write lock; no other thread exists yet, so it is
    // never contended here
    RuntimeNamespaceWriteLocker init_lock(*this);
    rpriv->qoreNS = new QoreNamespace("Qore");
    QoreNamespace& qns = *rpriv->qoreNS;

    // now add hashdecls
    hashdeclStatInfo = init_hashdecl_StatInfo(qns);
    init_hashdecl_GetOptOptionInfo(qns);
    hashdeclDirStatInfo = init_hashdecl_DirStatInfo(qns);
    hashdeclFilesystemInfo = init_hashdecl_FilesystemInfo(qns);
    preinitTimeZoneClass();
    hashdeclDateTimeInfo = init_hashdecl_DateTimeInfo(qns);
    hashdeclIsoWeekInfo = init_hashdecl_IsoWeekInfo(qns);
    hashdeclCallStackInfo = init_hashdecl_CallStackInfo(qns);
    hashdeclThreadCancelInfo = init_hashdecl_ThreadCancelInfo(qns);
    hashdeclThreadCpuTimeInfo = init_hashdecl_ThreadCpuTimeInfo(qns);
    hashdeclExceptionInfo = init_hashdecl_ExceptionInfo(qns);
    hashdeclStatementInfo = init_hashdecl_StatementInfo(qns);
    // DataBreakpointHit and DataBreakpointInfo have a DataBreakpointTarget member
    hashdeclDataBreakpointTarget = init_hashdecl_DataBreakpointTarget(qns);
    hashdeclDataBreakpointHit = init_hashdecl_DataBreakpointHit(qns);
    hashdeclDataBreakpointInfo = init_hashdecl_DataBreakpointInfo(qns);
    hashdeclStepInTargetInfo = init_hashdecl_StepInTargetInfo(qns);
    hashdeclJumpTargetInfo = init_hashdecl_JumpTargetInfo(qns);
    hashdeclNetIfInfo = init_hashdecl_NetIfInfo(qns);
    hashdeclScanStatsInfo = init_hashdecl_ScanStatsInfo(qns);
    hashdeclScanWaitInfo = init_hashdecl_ScanWaitInfo(qns);
    hashdeclSourceLocationInfo = init_hashdecl_SourceLocationInfo(qns);
    hashdeclParseDiagnosticSpanInfo = init_hashdecl_ParseDiagnosticSpanInfo(qns);
    hashdeclParseDiagnosticRelatedLocationInfo = init_hashdecl_ParseDiagnosticRelatedLocationInfo(qns);
    hashdeclParseDiagnosticEditInfo = init_hashdecl_ParseDiagnosticEditInfo(qns);
    hashdeclParseDiagnosticFixInfo = init_hashdecl_ParseDiagnosticFixInfo(qns);
    hashdeclParseDiagnosticInfo = init_hashdecl_ParseDiagnosticInfo(qns);
    hashdeclRuntimeDiagnosticInfo = init_hashdecl_RuntimeDiagnosticInfo(qns);
    hashdeclProgramThreadEventOptions = init_hashdecl_ProgramThreadEventOptions(qns);
    hashdeclProgramThreadInfo = init_hashdecl_ProgramThreadInfo(qns);
    hashdeclProgramThreadSubscription = init_hashdecl_ProgramThreadSubscription(qns);
    hashdeclProgramThreadEvent = init_hashdecl_ProgramThreadEvent(qns);
    hashdeclObjectSerializationInfo = init_hashdecl_ObjectSerializationInfo(qns);
    hashdeclSerializationInfo = init_hashdecl_SerializationInfo(qns);
    hashdeclIndexedObjectSerializationInfo = init_hashdecl_IndexedObjectSerializationInfo(qns);
    hashdeclHashSerializationInfo = init_hashdecl_HashSerializationInfo(qns);
    hashdeclListSerializationInfo = init_hashdecl_ListSerializationInfo(qns);
    hashdeclUrlInfo = init_hashdecl_UrlInfo(qns);
    hashdeclUrlParseWarningInfo = init_hashdecl_UrlParseWarningInfo(qns);
    hashdeclHttpContentTypeInfo = init_hashdecl_HttpContentTypeInfo(qns);
    hashdeclModuleParseOptionMaskInfo = init_hashdecl_ModuleParseOptionMaskInfo(qns);
    hashdeclFtpResponseInfo = init_hashdecl_FtpResponseInfo(qns);
    hashdeclFtpEntryInfo = init_hashdecl_FtpEntryInfo(qns);
    preinitAbstractPollableIoObjectClass();
    hashdeclExtraPollFdInfo = init_hashdecl_ExtraPollFdInfo(qns);
    hashdeclSocketPollInfo = init_hashdecl_SocketPollInfo(qns);
    hashdeclDatagramInfo = init_hashdecl_DatagramInfo(qns);
    hashdeclQuicGoawayStateInfo = init_hashdecl_QuicGoawayStateInfo(qns);
    hashdeclLingeringCloseInfo = init_hashdecl_LingeringCloseInfo(qns);
    hashdeclPeerCredentialsInfo = init_hashdecl_PeerCredentialsInfo(qns);
    preinitReadOnlyFileClass();
    preinitFileClass();
    hashdeclPipeInfo = init_hashdecl_PipeInfo(qns);
    hashdeclSseMessageInfo = init_hashdecl_SseMessageInfo(qns);
    hashdeclPortRangeInfo = init_hashdecl_PortRangeInfo(qns);
    hashdeclFilesystemPathInfo = init_hashdecl_FilesystemPathInfo(qns);
    hashdeclFilesystemSecurityConfigInfo = init_hashdecl_FilesystemSecurityConfigInfo(qns);
    hashdeclNetworkSecurityConfigInfo = init_hashdecl_NetworkSecurityConfigInfo(qns);
    hashdeclSandboxConfigInfo = init_hashdecl_SandboxConfigInfo(qns);
    hashdeclImmediateCallerInfo = init_hashdecl_ImmediateCallerInfo(qns);
    hashdeclSandboxNetworkFixture = init_hashdecl_SandboxNetworkFixture(qns);
    hashdeclSandboxTimeZonePathInfo = init_hashdecl_SandboxTimeZonePathInfo(qns);
    hashdeclSandboxCpuPeriodInfo = init_hashdecl_SandboxCpuPeriodInfo(qns);
    hashdeclSandboxCallCpuInfo = init_hashdecl_SandboxCallCpuInfo(qns);
    hashdeclSandboxAsyncQueueInfo = init_hashdecl_SandboxAsyncQueueInfo(qns);
    hashdeclSandboxAccessRefusalInfo = init_hashdecl_SandboxAccessRefusalInfo(qns);

    enumHTTP2Mode = init_enum_HTTP2Mode(qns);
    enumHTTP3Mode = init_enum_HTTP3Mode(qns);
    enumTlsVerifyMode = init_enum_TlsVerifyMode(qns);
    enumExecMode = init_enum_ExecMode(qns);
    enumDateUnit = init_enum_DateUnit(qns);
    enumUrlParseMode = init_enum_UrlParseMode(qns);

    hashdeclPasswordHashOptions = init_hashdecl_PasswordHashOptions(qns);
    hashdeclPasswordHashInfo = init_hashdecl_PasswordHashInfo(qns);
    enumPasswordHashAlgorithm = init_enum_PasswordHashAlgorithm(qns);

    // pre-init serializable class before Thread namespace so that classes
    // with vparent=Serializable (e.g. AbstractPoolableResource) can resolve it
    preinitSerializableClass();

    // add Thread namespace (save pointer for late-bound classes that depend on AbstractIterator)
    QoreNamespace* thread_ns = get_thread_ns(qns);
    qore_ns_private::addNamespace(qns, thread_ns);

    // pre-init classes
    preinitInputStreamClass();
    preinitOutputStreamClass();

    preinitAbstractPollOperationClass();  // shell only; full init after SocketPollResultInfo
    qns.addSystemClass(initSocketPollOperationBaseClass(qns));
    preinitSocketClass();
    qns.addSystemClass(initSocketPollOperationClass(qns));
    qns.addSystemClass(initFilePollOperationClass(qns));
    qns.addSystemClass(initAbstractPollableIoObjectClass(qns));
    qns.addSystemClass(initAbstractPollableIoObjectBaseClass(qns));

    // add stream classes
    qns.addSystemClass(initStreamBaseClass(qns));
    qns.addSystemClass(initInputStreamClass(qns));
    qns.addSystemClass(initOutputStreamClass(qns));
    qns.addSystemClass(initTransformClass(qns));
    qns.addSystemClass(initTransformInputStreamClass(qns));
    qns.addSystemClass(initTransformOutputStreamClass(qns));
    qns.addSystemClass(initBinaryInputStreamClass(qns));
    qns.addSystemClass(initStringInputStreamClass(qns));
    qns.addSystemClass(initFileInputStreamClass(qns));
    qns.addSystemClass(initEncodingConversionInputStreamClass(qns));
    qns.addSystemClass(initEncodingConversionOutputStreamClass(qns));
    qns.addSystemClass(initBinaryOutputStreamClass(qns));
    qns.addSystemClass(initStringOutputStreamClass(qns));
    qns.addSystemClass(initFileOutputStreamClass(qns));
    qns.addSystemClass(initPipeInputStreamClass(qns));
    qns.addSystemClass(initPipeOutputStreamClass(qns));
    qns.addSystemClass(initStdoutOutputStreamClass(qns));
    qns.addSystemClass(initStderrOutputStreamClass(qns));
    qns.addSystemClass(initStreamPipeClass(qns));
    qns.addSystemClass(initDigestClass(qns));
    qns.addSystemClass(initWebSocketCloseRecordClass(qns));
    qns.addSystemClass(initStreamWriterClass(qns));
    qns.addSystemClass(initStreamReaderClass(qns));
    qns.addSystemClass(initBufferedStreamReaderClass(qns));

    // add system object types
    qns.addSystemClass(initTimeZoneClass(qns));
    preinitSSLPrivateKeyClass();
    preinitSSLCertificateClass();
    hashdeclSSLKeyOptions = init_hashdecl_SSLKeyOptions(qns);
    hashdeclSSLCertificateOptions = init_hashdecl_SSLCertificateOptions(qns);
    qns.addSystemClass(initSSLCertificateClass(qns));
    qns.addSystemClass(initSSLTrustStoreClass(qns));
    qns.addSystemClass(initSSLPrivateKeyClass(qns));
    // FastCell and HttpFastRoutes must be before Socket, which takes HttpFastRoutes in Socket::setHttpFastRoutes()
    qns.addSystemClass(initFastCellClass(qns));
    qns.addSystemClass(initFastResponseSlotClass(qns));
    qns.addSystemClass(initHttpFastRoutesClass(qns));
    qns.addSystemClass(initSocketClass(qns));
    qns.addSystemClass(initSendRateMonitorClass(qns));
    qns.addSystemClass(initEventNotifierClass(qns));
    // EventPollInfo/TimerEventInfo must be initialized before initEventLoopClass which uses them
    // EventPollInfo references AbstractPollableIoObject; must be after initSocketClass
    hashdeclEventPollInfo = init_hashdecl_EventPollInfo(qns);
    // TimerEventInfo has no special dependencies
    hashdeclTimerEventInfo = init_hashdecl_TimerEventInfo(qns);
    qns.addSystemClass(initEventLoopClass(qns));
    // Init hashdecls that reference Socket, AbstractPollOperation, and Queue classes.
    // SocketPollOperationInfo references SocketPollResultInfo through resultQueue.
    // Must be after initSocketClass, preinitAbstractPollOperationClass, and get_thread_ns (Queue).
    // Must be before initAsyncIoControllerClass which references these hashdecls.
    hashdeclSocketPollResultInfo = init_hashdecl_SocketPollResultInfo(qns);
    // SocketPollOperationInfo references SocketPollStateInfo through stateQueue
    hashdeclSocketPollStateInfo = init_hashdecl_SocketPollStateInfo(qns);
    hashdeclSocketPollOperationInfo = init_hashdecl_SocketPollOperationInfo(qns);
    // Now that SocketPollResultInfo is available, finish AbstractPollOperation init
    // (adds onComplete(hash<SocketPollResultInfo>) which references the hashdecl)
    qns.addSystemClass(initAbstractPollOperationClass(qns));
    // DelegatingPollOperation must be after SocketPollResultInfo and SocketPollOperationBase
    qns.addSystemClass(initDelegatingPollOperationClass(qns));
    // FTP poll operations must be after SocketPollOperationBase
    qns.addSystemClass(initFtpControlPollOperationClass(qns));
    qns.addSystemClass(initFtpPortAcceptPollOperationClass(qns));
    qns.addSystemClass(initFtpDataPollOperationClass(qns));
    // AbstractHttpPollConnection must be before Http{1,2,3}ClientPollOperationBase
    qns.addSystemClass(initAbstractHttpPollConnectionClass(qns));
    // HttpClientConnectionBase must be after AbstractHttpPollConnection (vparent)
    qns.addSystemClass(initHttpClientConnectionBaseClass(qns));
    // HttpClientConnectionManagerBase must be after HttpClientConnectionBase
    qns.addSystemClass(initHttpClientConnectionManagerBaseClass(qns));
    // HttpIdlePollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttpIdlePollOperationBaseClass(qns));
    // HttpKeepAlivePollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttpKeepAlivePollOperationBaseClass(qns));
    // HttpAcceptPollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttpAcceptPollOperationBaseClass(qns));
    // Http2PollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttp2PollOperationBaseClass(qns));
    // HttpWebSocketPollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttpWebSocketPollOperationBaseClass(qns));
    // WebSocketClientPollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initWebSocketClientPollOperationBaseClass(qns));
    // PollPipeline must be after SocketPollOperationBase
    qns.addSystemClass(initPollPipelineClass(qns));
    // Http{1,2,3}ClientPollOperationBase must be after SocketPollOperationBase and AbstractHttpPollConnection
    qns.addSystemClass(initHttp1ClientPollOperationBaseClass(qns));
    qns.addSystemClass(initHttp3ClientPollOperationBaseClass(qns));
    // the class constant DefaultDrainTimeout is declared in its qpp file (qore#1789)
    qns.addSystemClass(initHttp3ServerPollOperationClass(qns));
    // Internal connection limit classes (not in public docs; not creatable by a program)
    qns.addSystemClass(initHttpConnectionSlotClass(qns));
    qns.addSystemClass(initHttpConnectionLimitClass(qns));
    qns.addSystemClass(initHttp2ClientPollOperationBaseClass(qns));
    // HttpClientPingPollOperationBase must be after SocketPollOperationBase
    qns.addSystemClass(initHttpClientPingPollOperationBaseClass(qns));
    // Qore::Http1Connection: C++ foundation for the upcoming HttpClientConnectionManager
    // C++ port (Phase P2 — see design/http-client-manager-cpp-port.md).  Must be after
    // Http1ClientPollOperationBase because it wraps that class internally.  Named
    // Http1Connection (not Http1ClientConnection) to avoid colliding with the
    // existing HttpClientIo::Http1ClientConnection module class.
    qns.addSystemClass(initHttp1ConnectionClass(qns));

    qns.addSystemClass(initLoggerInterfaceBaseClass(qns));  // must be before AsyncIoController and logger_bin module
    qns.addSystemClass(initAsyncIoControllerClass(qns));
    // to resolve circular dependencies: Program/Expression class, and SandboxManager, whose callGoverned() takes a
    // Program
    preinitProgramClass();
    // the host attestation classes (qore#8257): before SandboxManager, whose createHostAttestation() returns one
    qns.addSystemClass(initHostAttestationSnapshotClass(qns));
    qns.addSystemClass(initHostAttestationClass(qns));
    // the network fixture lease class (qore#8854): before SandboxManager, whose leaseNetworkFixture() returns one
    qns.addSystemClass(initSandboxNetworkLeaseClass(qns));
    qns.addSystemClass(initSandboxManagerClass(qns));  // must be before Program class
    // the lists and hashes that they mark as registered, or check, are the ones that the caller stores (qore#9670)
    for (const char* name : {"checkProcessWideRegistrationOf", "markProcessWideRegistrationOf",
            "isProcessWideRegistrationAllowedFor", "freezePublishedObjects", "checkPublication",
            "checkPublishedObjects", "checkUnrestrictedOrigin"}) {
        qore_set_method_args_by_identity(QC_SANDBOXMANAGER->findLocalStaticMethod(name));
    }
    qns.addSystemClass(initParseOptionsClass(qns));  // must be before Program class
    qns.addSystemClass(initExpressionClass(qns));
    preinitBreakpointClass();  // to resolve circular dependency Program/Breakpoint class
    qns.addSystemClass(initProgramControlClass(qns));
    qns.addSystemClass(initProgramClass(qns));
    qns.addSystemClass(initDebugProgramClass(qns));
    qns.addSystemClass(initBreakpointClass(qns));

    hashdeclRegexMatchInfo = init_hashdecl_RegexMatchInfo(qns);
    hashdeclFormatBounds = init_hashdecl_FormatBounds(qns);
    hashdeclUnicodeByteOrderInfo = init_hashdecl_UnicodeByteOrderInfo(qns);

    qns.addSystemClass(initRegexClass(qns));
    qns.addSystemClass(initRegexSubstClass(qns));
    qns.addSystemClass(initRegexExtractClass(qns));

    qns.addSystemClass(initTermIOSClass(qns));
    qns.addSystemClass(initReadOnlyFileClass(qns));
    qns.addSystemClass(initFileClass(qns));
    qns.addSystemClass(initDirClass(qns));
    qns.addSystemClass(initGetOptClass(qns));
    qns.addSystemClass(initCallContextClass(qns));
    qns.addSystemClass(initFtpClientClass(qns));

    // add HTTPClient namespace
    hashdeclHttpRedirectInfo = init_hashdecl_HttpRedirectInfo(qns);
    qns.addSystemClass(initHTTPClientClass(qns));

    qns.addSystemClass(initAbstractIteratorClass(qns));
    qns.addSystemClass(initAbstractQuantifiedIteratorClass(qns));
    qns.addSystemClass(initAbstractBidirectionalIteratorClass(qns));
    qns.addSystemClass(initAbstractQuantifiedBidirectionalIteratorClass(qns));
    qns.addSystemClass(initListIteratorClass(qns));
    qns.addSystemClass(initListReverseIteratorClass(qns));
    hashdeclKeyValueInfo = init_hashdecl_KeyValueInfo(qns);
    qns.addSystemClass(initHashIteratorClass(qns));
    qns.addSystemClass(initHashReverseIteratorClass(qns));
    qns.addSystemClass(initHashKeyIteratorClass(qns));
    qns.addSystemClass(initHashKeyReverseIteratorClass(qns));
    qns.addSystemClass(initHashPairIteratorClass(qns));
    qns.addSystemClass(initHashPairReverseIteratorClass(qns));
    qns.addSystemClass(initObjectIteratorClass(qns));
    qns.addSystemClass(initObjectReverseIteratorClass(qns));
    qns.addSystemClass(initObjectKeyIteratorClass(qns));
    qns.addSystemClass(initObjectKeyReverseIteratorClass(qns));
    qns.addSystemClass(initObjectPairIteratorClass(qns));
    qns.addSystemClass(initObjectPairReverseIteratorClass(qns));
    qns.addSystemClass(initHashListIteratorClass(qns));
    qns.addSystemClass(initHashListReverseIteratorClass(qns));
    qns.addSystemClass(initListHashIteratorClass(qns));
    qns.addSystemClass(initListHashReverseIteratorClass(qns));
    qns.addSystemClass(initAbstractLineIteratorClass(qns));
    qns.addSystemClass(initFileLineIteratorClass(qns));
    qns.addSystemClass(initDataLineIteratorClass(qns));
    qns.addSystemClass(initInputStreamLineIteratorClass(qns));
    qns.addSystemClass(initSingleValueIteratorClass(qns));
    qns.addSystemClass(initRangeIteratorClass(qns));
    qns.addSystemClass(initStringSplitIteratorClass(qns));
    qns.addSystemClass(initStringRegexSplitIteratorClass(qns));
    qns.addSystemClass(initRegexMatchIteratorClass(qns));
    qns.addSystemClass(initStringCharIteratorClass(qns));
    qns.addSystemClass(initStringIteratorClass(qns));
    qns.addSystemClass(initScannerClass(qns));
    qns.addSystemClass(initTreeMapClass(qns));
    qns.addSystemClass(initSerializableClass(qns));
    qns.addSystemClass(initSandboxSerializableClass(qns));

    // add ChannelIterator + Channel to Thread namespace now that AbstractIterator is available
    // preinit Channel first so QC_CHANNEL is available for ChannelIterator's constructor parameter
    hashdeclChannelTryResult = init_hashdecl_ChannelTryResult(*thread_ns);
    preinitChannelClass();
    thread_ns->addSystemClass(initChannelIteratorClass(*thread_ns));
    thread_ns->addSystemClass(initChannelClass(*thread_ns));

    init_qore_constants(qns);

    // set up Option namespace for Qore options
    QoreNamespace* option = new QoreNamespace("Qore::Option");
    init_option_constants(*option);
    qore_ns_private::addNamespace(qns, option);

    // create Qore::SQL namespace
    QoreNamespace* sqlns = new QoreNamespace("Qore::SQL");

    // mutation observer hashdecls must be added before the classes that reference their types
    hashdeclSqlMutationInfo = init_hashdecl_SqlMutationInfo(*sqlns);
    hashdeclSqlMutationEventInfo = init_hashdecl_SqlMutationEventInfo(*sqlns);
    hashdeclSqlMutationDecisionInfo = init_hashdecl_SqlMutationDecisionInfo(*sqlns);

    sqlns->addSystemClass(initColumnarResultClass(*sqlns));
    sqlns->addSystemClass(initAbstractSQLStatementClass(*sqlns));
    sqlns->addSystemClass(initAbstractDatasourceClass(*sqlns));
    // the constructors of Datasource and DatasourcePool take a DatasourceCreatorSnapshot, whose class returns a
    // Datasource (qore#8539)
    preinitDatasourceCreatorSnapshotClass();
    sqlns->addSystemClass(initDatasourceClass(*sqlns));
    sqlns->addSystemClass(initDatasourceCreatorSnapshotClass(*sqlns));
    sqlns->addSystemClass(initDatasourcePoolClass(*sqlns));
    sqlns->addSystemClass(initDatasourceCreatorProofClass(*sqlns));
    sqlns->addSystemClass(initSQLStatementClass(*sqlns));
    sqlns->addSystemClass(initSqlMutationDeclarationClass(*sqlns));

    init_dbi_functions(*sqlns);
    init_dbi_constants(*sqlns);
    qore_ns_private::addNamespace(qns, sqlns);

    // create get Qore::Err namespace with ERRNO constants
    QoreNamespace* Err = new QoreNamespace("Qore::Err");
    init_errno_constants(*Err);
    qore_ns_private::addNamespace(qns, Err);

    QoreNamespace* tns = new QoreNamespace("Qore::Type");
    init_type_constants(*tns);
    qore_ns_private::addNamespace(qns, tns);

    init_QC_Number_constants(qns);

    init_type_constants(qns);
    init_compression_constants(qns);
    init_crypto_constants(qns);
    init_misc_constants(qns);
    init_string_constants(qns);
    init_math_constants(qns);
    init_lib_constants(qns);

    init_string_functions(qns);
    init_time_functions(qns);
    init_lib_functions(qns);
#ifdef QORE_HAVE_ALLOC_TRACKING
    init_alloc_tracking_functions(qns);
#endif
    init_misc_functions(qns);
    // the lists and hashes that they register are the ones that the caller has, as the objects in the value can hold
    // weak references to them (qore#9670)
    for (const char* name : {"set_app_registry", "set_module_option"}) {
        qore_set_function_args_by_identity(qns, name);
    }
    init_websocket_functions(qns);
    init_list_functions(qns);
    init_type_functions(qns);
    init_pwd_functions(qns);
    init_math_functions(qns);
    init_env_functions(qns);
    init_thread_functions(qns);
    init_crypto_functions(qns);
    init_object_functions(qns);
    init_file_functions(qns);
    init_compression_functions(qns);
    init_context_functions(qns);
    init_RangeIterator_functions(qns);

#ifdef DEBUG
    init_debug_functions(qns);
#endif

    qore_ns_private::addNamespace(*this, rpriv->qoreNS);

    // last: the declarations of the static system namespace are not binary module declarations (qore#7533)
    mark_static_system_namespace_decls(*this);
}

StaticSystemNamespace::~StaticSystemNamespace() {
    ExceptionSink xsink;
    priv->deleteData(&xsink);
    priv->purge();
}

#ifdef DEBUG
thread_local constinit unsigned qore_root_ns_private::runtime_namespace_read_depth = 0;
#endif

// returns 0 for success, non-zero return value means error
int qore_root_ns_private::parseAddMethodToClassIntern(const QoreProgramLocation* loc, const NamedScope& scname, MethodVariantBase* qcmethod, bool static_flag) {
    std::unique_ptr<MethodVariantBase> v(qcmethod);

    // find class
    QoreClass* oc = parseFindScopedClassWithMethodInternError(loc, scname, true);
    if (!oc)
        return -1;

    return qore_class_private::addUserMethod(*oc, scname.getIdentifier(), v.release(), static_flag);
}

// returns a Qore-specific hint when a bareword matches a known keyword from Python, JS,
// Java, Ruby, Swift, or similar languages; or nullptr if no hint applies.  Used to help
// users (and AIs generating Qore code) translate from foreign syntax.
static const char* bareword_foreign_hint(const char* bword) {
    if (!bword) {
        return nullptr;
    }
    // null-like values (Python None, JS null/undefined, Ruby/Swift/Lua nil)
    if (!strcmp(bword, "None") || !strcmp(bword, "none")
        || !strcmp(bword, "nil") || !strcmp(bword, "undefined")) {
        return "did you mean 'NOTHING'?";
    }
    if (!strcmp(bword, "null")) {
        return "did you mean 'NOTHING' (absent value) or 'NULL' (SQL null sentinel)?";
    }
    // lowercase booleans (JS, Java, C, C++, Python lowercased)
    if (!strcmp(bword, "true")) {
        return "did you mean 'True'? Qore boolean constants are capitalized.";
    }
    if (!strcmp(bword, "false")) {
        return "did you mean 'False'? Qore boolean constants are capitalized.";
    }
    return nullptr;
}

// returns 0 for success, non-zero for error
QoreValue qore_root_ns_private::parseResolveBarewordIntern(const QoreProgramLocation* loc, const char* bword,
        const QoreTypeInfo*& typeInfo, bool& found) {
    assert(!found);
    QoreClass* pc = parse_get_class();

    printd(5, "qore_root_ns_private::parseResolveBarewordIntern() bword: %s pc: %p (%s)\n", bword, pc,
        pc ? pc->getName() : "<none>");

    bool abr = (bool)(parse_get_parse_options() & PO_ALLOW_BARE_REFS);

    // returns a reference to a local variable with the bareword's name, if there is one
    auto find_lvar_ref = [&](bool include_top_level) -> VarRefNode* {
        bool in_closure;
        LocalVar* id = find_local_var(bword, in_closure, include_top_level);
        if (!id) {
            return nullptr;
        }
        //printd(5, "qore_root_ns_private::parseResolveBarewordIntern() %s is an lvar: %p\n", bword, id);
        // Construct the VarRefNode first so in_closure marks the LocalVar closure-bound
        // (and clears any stale narrowed type) before reading its parse type (issue #10450).
        VarRefNode* rv = new VarRefNode(loc, strdup(bword), id, in_closure);
        typeInfo = id->parseGetTypeInfo();
        found = true;
        return rv;
    };

    // if bare refs are enabled, first look for a local variable; in a class, a top-level local variable has global
    // scope (it is in effect a global thread-local variable), so it is only found after the class's own members,
    // constants and static variables, like a global variable
    if (abr) {
        if (VarRefNode* vr = find_lvar_ref(!pc)) {
            return vr;
        }
    }

    // if there is a current parse class context, then check for class objects
    if (pc) {
        // if bare refs are enabled, check for member reference first
        if (abr && !qore_class_private::parseResolveInternalMemberAccess(pc, bword, typeInfo)) {
            found = true;
            return new SelfVarrefNode(loc, strdup(bword));
        }

        // now try to find a class constant with this name
        QoreValue rv = qore_class_private::parseFindConstantValue(pc, bword, typeInfo, found,
            qore_class_private::get(*pc), loc);
        if (found) {
            return rv.refSelf();
        }

        // now check for class static var reference
        const QoreClass* qc = nullptr;
        ClassAccess access;
        QoreVarInfo* vi = qore_class_private::parseFindStaticVar(pc, bword, qc, access);
        if (vi) {
            assert(qc);
            typeInfo = vi->getTypeInfo();
            found = true;
            //printd(5, "qore_root_ns_private::parseResolveBarewordIntern() resolved '%s' -> static var of class "
            //    "'%s'\n", bword, pc->getName());
            return new StaticClassVarRefNode(loc, bword, *qc, *vi);
        }

        // now look for a top-level local variable
        if (abr) {
            if (VarRefNode* vr = find_lvar_ref(true)) {
                return vr;
            }
        }
    }

    const bool defer_source_global = qore_aot_should_defer_source_symbol(loc, bword, QoreAOTSourceSymbolKind::Global);

    // try to resolve a global variable
    if (!defer_source_global && abr) {
        Var* v = parseFindGlobalVar(bword);
        if (v) {
            found = true;
            return new GlobalVarRefNode(loc, strdup(bword), v);
        }
    }

    // try to resolve constant
    // first try to find a namespace context
    QoreValue rv{};

    qore_ns_private* nscx = parse_get_ns();
    // a top-level statement has no namespace context: it is code of the root namespace, as a function declared outside
    // of a namespace is
    if (!nscx) {
        nscx = this;
    }
    //printd(5, "qore_root_ns_private::parseResolveBarewordIntern() bword: %s nscx: %p ('%s' root: %d)\n", bword,
    //  nscx, nscx ? nscx->name.c_str() : "n/a", nscx ? nscx->root : false);
    if (!defer_source_global && nscx) {
        rv = nscx->getConstantValue(bword, typeInfo, found, loc);
        if (found) {
            //printd(5, "qore_root_ns_private::parseResolveBarewordIntern() bword: %s nscx: %p (%s) got rv: %s\n",
            //  bword, nscx, nscx ? nscx->name.c_str() : "n/a", rv.getTypeName());
            return rv.refSelf();
        }
    }

    if (!defer_source_global) {
        rv = parseFindOnlyConstantValueIntern(loc, bword, typeInfo, found);
        if (found) {
            return rv.refSelf();
        }
    }

    if (const char* hint = bareword_foreign_hint(bword)) {
        parse_error(*loc, "cannot resolve bareword '%s' to any reachable object; %s", bword, hint);
    } else if (abr && qore_aot_source_parse_active()) {
        typeInfo = autoTypeInfo;
        found = true;
        return new DeferredStaticClassMemberRefNode(loc, "", bword);
    } else {
        // gather near-match candidates from the scopes that were just searched to suggest a likely fix
        QoreSuggestionList sl(bword);
        // local variables (only reachable when bare references are enabled)
        if (abr) {
            // the top of the stack can be a block-start marker with no lvar; skip it before
            // dereferencing names, then nextSearch() maintains the "lvar is set" invariant
            // (cf. find_local_var())
            VNode* vnode = getVStack();
            if (vnode && !vnode->lvar) {
                vnode = vnode->nextSearch();
            }
            for (; vnode; vnode = vnode->nextSearch()) {
                sl.add(vnode->getName());
            }
        }
        // class constants and static variables in the current class context
        if (pc) {
            QoreClassConstantIterator cci(*pc);
            while (cci.next()) {
                sl.add(cci.get().getName());
            }
            QoreClassStaticMemberIterator csi(*pc);
            while (csi.next()) {
                sl.add(csi.getName());
            }
        }
        // root constants (committed constants flattened across namespaces)
        for (auto& i : cnmap) {
            sl.add(i.first.c_str());
        }
        // global variables (committed global vars flattened across namespaces; only reachable
        // when bare references are enabled)
        if (abr) {
            for (auto& i : varmap) {
                sl.add(i.first.c_str());
            }
        }

        std::string sugg = sl.getHint();
        if (!sugg.empty()) {
            parse_error(*loc, "cannot resolve bareword '%s' to any reachable object; %s", bword, sugg.c_str());
        } else {
            parse_error(*loc, "cannot resolve bareword '%s' to any reachable object", bword);
        }
    }

    //printd(5, "qore_root_ns_private::parseResolveBarewordIntern() this: %p '%s' abr: %d\n", this, bword, abr);
    return QoreValue();
}

// returns the first class with the name, in the order of unqualified class resolution, for which check() returns
// true: the class of the Qore namespace, the class of the current namespace, the class that the root index gives
// (the first one declared at the lowest depth), the classes of namespaces with class handlers, the class being parsed
// and its parent classes with the name, and then the other
// classes with the name in other namespaces, by the depth and then the path of their namespace, so that a class with
// the name that does not provide a member does not hide one that does (issue #1527)
QoreClass* qore_root_ns_private::parseFindClassWithMember(const char* cname,
        const std::function<bool(QoreClass*)>& check, bool all_classes) {
    assert(cname);
    std::vector<QoreClass*> tried;
    tried.reserve(4);
    auto try_class = [&tried, &check](QoreClass* qc) -> bool {
        if (!qc || std::find(tried.begin(), tried.end(), qc) != tried.end()) {
            return false;
        }
        tried.push_back(qc);
        return check(qc);
    };

    if (!useBrokenNamespaceResolutionParse()) {
        QoreClass* qc = parseFindQoreClassIntern(cname);
        if (try_class(qc)) {
            return qc;
        }
    }
    if (qore_ns_private* nscx = parse_get_ns()) {
        QoreClass* qc = nscx->parseFindLocalClass(cname);
        if (try_class(qc)) {
            return qc;
        }
    }
    {
        clmap_t::iterator i = clmap.find(cname);
        if (i != clmap.end() && try_class(i->second.obj)) {
            return i->second.obj;
        }
    }
    {
        NamespaceDepthListIterator nhi(nshlist);
        while (nhi.next()) {
            QoreClass* qc = nhi.get()->findLoadClass(cname);
            if (try_class(qc)) {
                return qc;
            }
        }
    }
    // without all_classes, only the classes of unqualified class resolution
    if (!all_classes) {
        return nullptr;
    }
    // the class being parsed and its parent classes with the name
    {
        std::vector<QoreClass*> parents;
        parseGetParentClassesWithName(cname, parents);
        for (QoreClass* qc : parents) {
            if (try_class(qc)) {
                return qc;
            }
        }
    }
    // the other classes with the name, in an order that does not depend on where the namespaces are in memory
    struct candidate_t {
        unsigned depth;
        std::string path;
        QoreClass* cls;
    };
    std::vector<candidate_t> others;
    ConstAllNamespacesIterator ai(nsmap);
    while (ai.next()) {
        qore_ns_private* nsp = ai.get()->priv;
        QoreClass* oc = nsp->parseFindLocalClass(cname);
        if (oc && std::find(tried.begin(), tried.end(), oc) == tried.end()) {
            others.push_back({nsp->depth, nsp->getPath(), oc});
        }
    }
    std::sort(others.begin(), others.end(), [](const candidate_t& a, const candidate_t& b) {
        return a.depth != b.depth ? a.depth < b.depth : a.path < b.path;
    });
    for (auto& i : others) {
        if (try_class(i.cls)) {
            return i.cls;
        }
    }
    return nullptr;
}

static void get_parent_classes_with_name(const qore_class_private& qc, const char* cname,
        std::vector<QoreClass*>& parents, std::vector<const qore_class_private*>& seen) {
    // a walk with a stack of its own, in the order of the recursion that it replaces (depth-first, each class entered
    // once), as the depth of a hierarchy could exhaust the thread's stack (qore#7539)
    std::unordered_set<const qore_class_private*> seen_set(seen.begin(), seen.end());
    auto enter = [&](const qore_class_private& c) -> bool {
        if (!c.scl || !seen_set.insert(&c).second) {
            return false;
        }
        seen.push_back(&c);
        return true;
    };
    struct Frame {
        const BCList* list;
        size_t next;
    };
    std::vector<Frame> stack;
    if (enter(qc)) {
        stack.push_back({qc.scl, 0});
    }
    while (!stack.empty()) {
        Frame& f = stack.back();
        if (f.next >= f.list->size()) {
            stack.pop_back();
            continue;
        }
        QoreClass* pc = (*f.list)[f.next++]->sclass;
        if (!pc) {
            continue;
        }
        if (!strcmp(pc->getName(), cname) && std::find(parents.begin(), parents.end(), pc) == parents.end()) {
            parents.push_back(pc);
        }
        const qore_class_private& pcp = *qore_class_private::get(*pc);
        // f is not used after this: the vector can be reallocated
        if (enter(pcp)) {
            stack.push_back({pcp.scl, 0});
        }
    }
}

// adds the class being parsed, if it has the name, and its parent classes with the name, depth-first in declaration
// order, as the methods of the hierarchy are searched (issue #1527)
void qore_root_ns_private::parseGetParentClassesWithName(const char* cname, std::vector<QoreClass*>& parents) {
    const qore_class_private* cc = parse_get_class_priv();
    if (!cc) {
        return;
    }
    if (!strcmp(cc->name.c_str(), cname)) {
        parents.push_back(cc->cls);
    }
    std::vector<const qore_class_private*> seen;
    get_parent_classes_with_name(*cc, cname, parents, seen);
}

// returns the first class from parseGetParentClassesWithName() that the context has private access to and that has
// a method with the name (static first) other than copy(), and the method (issue #1527)
QoreClass* qore_root_ns_private::parseFindParentClassWithMethod(const char* cname, const char* mname,
        const qore_class_private* class_ctx, const QoreMethod*& method) {
    method = nullptr;
    if (!class_ctx) {
        return nullptr;
    }
    std::vector<QoreClass*> parents;
    parseGetParentClassesWithName(cname, parents);
    for (QoreClass* parent : parents) {
        // a class inherited private:internal along the path is not accessible
        if (!qore_class_private::parseCheckPrivateClassAccess(*parent, class_ctx)) {
            continue;
        }
        const QoreMethod* m = qore_class_private::get(*parent)->parseFindAnyMethodStaticFirst(mname, class_ctx);
        if (m && (m->isStatic() || strcmp(m->getName(), "copy"))) {
            method = m;
            return parent;
        }
    }
    return nullptr;
}

// resolves "Class::name" as a constant or static variable of a class with that name (see parseFindClassWithMember())
QoreValue qore_root_ns_private::parseResolveClassConstantInAnyClass(const QoreProgramLocation* loc, const char* cname,
        const char* name, const QoreTypeInfo*& typeInfo, bool& found) {
    assert(!found);
    QoreValue rv;
    parseFindClassWithMember(cname, [&](QoreClass* qc) -> bool {
        rv = qore_ns_private::parseResolveReferencedClassConstant(loc, qc, name, typeInfo, found);
        return found;
    });
    return rv;
}

QoreValue qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(const QoreProgramLocation* loc,
        const NamedScope& nscope, const QoreTypeInfo*& typeInfo, bool& found) {
    assert(nscope.size() > 1);
    assert(!found);

    unsigned m = 0;
    QoreValue rv{};

    bool abr = (bool)(parse_get_parse_options() & PO_ALLOW_BARE_REFS);
    std::string source_class_path;
    for (unsigned i = 0; i < (nscope.size() - 1); ++i) {
        if (i) {
            source_class_path += "::";
        }
        source_class_path += nscope[i];
    }
    // Only whether to defer: the matched path itself must not be substituted for
    // the written scope here -- see the DeferredStaticClassMemberRefNode below.
    const bool defer_source_class_member = qore_aot_should_defer_source_symbol(loc,
        source_class_path.c_str(), QoreAOTSourceSymbolKind::Class);

    if (!defer_source_class_member) {
        // try to check in current namespace first
        qore_ns_private* nscx = parse_get_ns();
        printd(5, "qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(%s) ns: %p (%s)\n", nscope.ostr,
            nscx, nscx ? nscx->name.c_str() : "n/a");
        if (nscx) {
            QoreNamespace* ns = nscx->parseFindLocalNamespace(nscope[0]);
            if (ns) {
                rv = ns->priv->parseCheckScopedReference(loc, nscope, m, typeInfo, found, abr);
                if (found) {
                    printd(5, "qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(%s) found current " \
                        "ns: %s\n", nscope.ostr, rv.getFullTypeName());
                    return rv;
                }
            }
        }
    }

    // iterate all namespaces with the initial name and look for the match
    if (!defer_source_class_member) {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            printd(5, "qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(%s) ns: %p (%s)\n",
                nscope.ostr, nmi.get(), nmi.get()->name.c_str());
            rv = nmi.get()->parseCheckScopedReference(loc, nscope, m, typeInfo, found, abr);
            if (found) {
                printd(5, "qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(%s) found ns map: %s\n",
                    nscope.ostr, rv.getFullTypeName());
                return rv;
            }
        }
    }

    // now look for class constants if there is only a single namespace or class name in the beginning
    if (!defer_source_class_member && nscope.size() == 2) {
        rv = parseResolveClassConstantInAnyClass(loc, nscope[0], nscope.getIdentifier(), typeInfo, found);
        if (found) {
            printd(5, "qore_root_ns_private::parseResolveReferencedScopedReferenceIntern(%s) found class " \
                "constant: %s\n", nscope.ostr, rv.getFullTypeName());
            return rv;
        }
    }

    if (qore_aot_source_parse_active() && nscope.size() == 1) {
        const char* name = nscope.getIdentifier();
        typeInfo = autoTypeInfo;
        found = true;
        return new DeferredStaticClassMemberRefNode(loc, "", name);
    }

    if (qore_aot_source_parse_active() && nscope.size() >= 2) {
        typeInfo = autoTypeInfo;
        found = true;
        // Defer with the scope the SOURCE wrote, never with the manifest's class path.
        //
        // Unlike `new Ns::Thing()` or a static method receiver, the scope of a
        // constant or static variable reference is not necessarily a class: in
        // `A::B` -- the only shape that reaches here -- `A` may equally be a
        // namespace.  The manifest lookup asks only about CLASSES, and when the
        // written scope has no `::` its fallback matches one by terminal
        // identifier alone, across namespaces.  So a namespace-qualified constant
        // `Fsm::FSM_EXEC_STATUS_RUNNING` matched an unrelated class `Fsm::Fsm` and
        // was rewritten to `Fsm::Fsm::FSM_EXEC_STATUS_RUNNING`, which resolves to
        // nothing and throws STATIC-VAR-ERROR at runtime -- naming a symbol whose
        // own file was never edited.  It only bit an incremental build, because a
        // whole-group parse has the provider in the parse set and does not defer
        // at all, so discarding the object cache "fixed" it.
        //
        // The match still decides WHETHER to defer.  It cannot improve the path:
        // an exact match makes the substitution a no-op, so the fallback is the
        // only case it changes, and that is the unsound one.  The runtime resolver
        // tries a global variable, then a namespace constant, then a class static
        // member/constant on the path it is handed, and finds an unqualified class
        // name by namespace priority -- so the written form resolves everything
        // the rewritten one did, and the namespace cases besides.
        return new DeferredStaticClassMemberRefNode(loc, source_class_path.c_str(),
            nscope.getIdentifier());
    }

    // raise parse exception
    if (m != (nscope.size() - 1)) {
        parse_error(*loc, "cannot find any namespace or class '%s' in '%s' providing a constant or static class " \
            "variable '%s'", nscope[m], nscope.ostr, nscope.getIdentifier());
    } else {
        QoreString err;
        err.sprintf("cannot resolve bareword '%s' to any reachable object in any namespace or class '",
            nscope.getIdentifier());
        for (unsigned i = 0; i < (nscope.size() - 1); i++) {
            err.concat(nscope[i]);
            if (i != (nscope.size() - 2))
                err.concat("::");
        }
        err.concat("'");
        parse_error(*loc, err.c_str());
    }

    printd(5, "RootQoreNamespace::parseResolveReferencedScopedReferenceIntern(%s) not found\n", nscope.ostr);
    return QoreValue();
}

// private
QoreClass* qore_root_ns_private::parseFindScopedClassWithMethodIntern(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 2);

    QoreClass* oc;

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            if ((oc = nmi.get()->parseMatchScopedClassWithMethod(nscope, matched)))
                return oc;
        }
    }

    return nullptr;
}

TypedHashDecl* qore_root_ns_private::parseFindScopedHashDeclIntern(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            TypedHashDecl* hd;
            //printd(5, "qore_root_ns_private::parseFindScopedHashDeclIntern(%s) ns: %p (%s)\n", nscope.ostr, nmi.get(), nmi.get()->name.c_str());
            if ((hd = nmi.get()->parseMatchScopedHashDecl(nscope, matched)))
                return hd;
        }
    }

    return nullptr;
}

TypedHashDecl* qore_root_ns_private::parseFindHashDecl(const QoreProgramLocation* loc, const NamedScope& nscope) {
    TypedHashDecl* hd;
    // if there is no namespace specified, then just find class
    if (nscope.size() == 1) {
        hd = parseFindHashDeclIntern(nscope.ostr);
        if (!hd) {
            QoreSuggestionList sl(nscope.ostr);
            for (auto& i : thdmap) {
                sl.add(i.first.c_str());
            }
            std::string hint = sl.getHint();
            if (!hint.empty()) {
                parse_error(*loc, "reference to undefined hashdecl '%s'; %s", nscope.ostr, hint.c_str());
            } else {
                parse_error(*loc, "reference to undefined hashdecl '%s'", nscope.ostr);
            }
        }
        return hd;
    }

    unsigned m = 0;
    hd = parseFindScopedHashDeclIntern(nscope, m);
    if (hd)
        return hd;

    if (m != (nscope.size() - 1))
        parse_error(*loc, "cannot resolve namespace '%s' in '%s'", nscope[m], nscope.ostr);
    else {
        QoreString err;
        err.sprintf("cannot find hashdecl '%s' in any namespace '", nscope.getIdentifier());
        for (unsigned i = 0; i < (nscope.size() - 1); i++) {
            err.concat(nscope[i]);
            if (i != (nscope.size() - 2))
                err.concat("::");
        }
        err.concat("'");
        parse_error(*loc, err.getBuffer());
    }

    printd(5, "qore_root_ns_private::parseFindHashDecl('%s') returning %p\n", nscope.ostr, hd);
    return hd;
}

const QoreEnumDecl* qore_root_ns_private::parseFindScopedEnumIntern(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            const QoreEnumDecl* ed;
            if ((ed = nmi.get()->parseMatchScopedEnum(nscope, matched))) {
                return ed;
            }
        }
    }

    return nullptr;
}

TypedefEntry* qore_root_ns_private::parseFindScopedTypedefIntern(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            TypedefEntry* td;
            if ((td = nmi.get()->parseMatchScopedTypedef(nscope, matched))) {
                return td;
            }
        }
    }

    return nullptr;
}

const QoreEnumDecl* qore_root_ns_private::parseFindEnum(const QoreProgramLocation* loc, const NamedScope& nscope) {
    const QoreEnumDecl* ed;
    // if there is no namespace specified, then just find enum
    if (nscope.size() == 1) {
        ed = parseFindEnumIntern(nscope.ostr);
        if (!ed) {
            parse_error(*loc, "reference to undefined enum '%s'", nscope.ostr);
        }
        return ed;
    }

    unsigned m = 0;
    ed = parseFindScopedEnumIntern(nscope, m);
    if (ed) {
        return ed;
    }

    if (m != (nscope.size() - 1)) {
        parse_error(*loc, "cannot resolve namespace '%s' in '%s'", nscope[m], nscope.ostr);
    } else {
        QoreString err;
        err.sprintf("cannot find enum '%s' in any namespace '", nscope.getIdentifier());
        for (unsigned i = 0; i < (nscope.size() - 1); i++) {
            err.concat(nscope[i]);
            if (i != (nscope.size() - 2)) {
                err.concat("::");
            }
        }
        err.concat("'");
        parse_error(*loc, err.getBuffer());
    }

    return ed;
}

const QoreClass* qore_root_ns_private::runtimeFindScopedClassWithMethod(const NamedScope& scname) const {
    RuntimeNamespaceReadLocker rnl(*this);
    // must have at least 2 elements
    assert(scname.size() > 1);

    if (scname.size() == 2) {
        return runtimeFindClass(scname[0]);
    }

    return runtimeFindScopedClassWithMethodIntern(scname);
}

const QoreClass* qore_root_ns_private::runtimeFindScopedClassWithMethodIntern(const NamedScope& nscope) const {
    RuntimeNamespaceReadLocker rnl(*this);
    assert(nscope.size() > 2);

    // iterate all namespaces with the initial name and look for the match
    {
        ConstNamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            const QoreClass* oc;
            if ((oc = nmi.get()->runtimeMatchScopedClassWithMethod(nscope)))
                return oc;
        }
    }

    return nullptr;
}

const QoreClass* qore_root_ns_private::runtimeFindScopedClass(const NamedScope& nscope) const {
    RuntimeNamespaceReadLocker rnl(*this);
    if (nscope.size() == 1)
        return runtimeFindClass(nscope.ostr);

    // iterate all namespaces with the initial name and look for the match
    {
        ConstNamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            const QoreClass* oc;
            //printd(5, "qore_root_ns_private::runtimeFindScopedClass(%s) ns: %p (%s)\n", nscope.ostr, nmi.get(), nmi.get()->name.c_str());
            const qore_ns_private* ns;
            if ((oc = nmi.get()->runtimeMatchClass(nscope, ns)))
                return oc;
        }
    }

    return nullptr;
}

QoreClass* qore_root_ns_private::parseFindScopedClassIntern(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            QoreClass* oc;
            //printd(5, "qore_root_ns_private::parseFindScopedClassIntern(%s) ns: %p (%s) matched: %d\n", nscope.ostr, nmi.get(), nmi.get()->name.c_str(), matched);
            if ((oc = nmi.get()->parseMatchScopedClass(nscope, matched)))
                return oc;
        }
    }

    return nullptr;
}

QoreClass* qore_root_ns_private::parseFindScopedClassIntern(const QoreProgramLocation* loc, const NamedScope& nscope, bool raise_error) {
    QoreClass* oc;
    // if there is no namespace specified, then just find class
    if (nscope.size() == 1) {
        oc = parseFindClassIntern(nscope.ostr);
        if (!oc && raise_error) {
            // suggest a near-match from the known class names
            QoreSuggestionList sl(nscope.ostr);
            for (auto& i : clmap) {
                sl.add(i.first.c_str());
            }
            std::string hint = sl.getHint();
            if (!hint.empty()) {
                parse_error(*loc, "reference to undefined class '%s'; %s", nscope.ostr, hint.c_str());
            } else {
                parse_error(*loc, "reference to undefined class '%s'", nscope.ostr);
            }
        }
        return oc;
    }

    unsigned m = 0;
    oc = parseFindScopedClassIntern(nscope, m);
    if (oc)
        return oc;

    if (raise_error) {
        if (m != (nscope.size() - 1)) {
            parse_error(*loc, "cannot resolve namespace '%s' in '%s'", nscope[m], nscope.ostr);
        } else {
            QoreString err;
            err.sprintf("cannot find class '%s' in any namespace '", nscope.getIdentifier());
            for (unsigned i = 0; i < (nscope.size() - 1); i++) {
                err.concat(nscope[i]);
                if (i != (nscope.size() - 2))
                    err.concat("::");
            }
            err.concat("'");
            parse_error(*loc, err.getBuffer());
        }
    }

    printd(5, "qore_root_ns_private::parseFindScopedClassIntern('%s') returning %p\n", nscope.ostr, oc);
    return oc;
}

QoreClass* qore_root_ns_private::parseFindScopedClassWithMethodInternError(const QoreProgramLocation* loc, const NamedScope& scname, bool error) {
    // must have at least 2 elements
    assert(scname.size() > 1);

    QoreClass* oc;

    if (scname.size() == 2) {
        oc = parseFindClassIntern(scname[0]);
        if (!oc && error)
            parse_error(*loc, "reference to undefined class '%s' in '%s()'", scname[0], scname.ostr);
        return oc;
    }

    unsigned m = 0;
    oc = parseFindScopedClassWithMethodIntern(scname, m);
    if (!oc && error) {
        if (m >= (scname.size() - 2))
            parse_error(*loc, "cannot resolve class '%s' in '%s()'", scname[m], scname.ostr);
        else  {
            QoreString err;
            err.sprintf("cannot find class '%s' in any namespace '", scname[scname.size() - 2]);
            for (unsigned i = 0; i < (scname.size() - 2); i++) {
                err.concat(scname.get(i));
                if (i != (scname.size() - 3))
                    err.concat("::");
            }
            err.concat("'");
            parse_error(*loc, err.getBuffer());
        }
    }

    printd(5, "qore_ns_private::parseFindScopedClassWithMethodIntern('%s') returning %p\n", scname.ostr, oc);
    return oc;
}

QoreClass* qore_root_ns_private::parseFindClassWithStaticMethodIntern(const char* cname, const char* mname,
        const qore_class_private* class_ctx, const QoreMethod** method, bool all_classes) {
    assert(cname);
    assert(mname);

    if (method) {
        *method = nullptr;
    }

    // the first class with the name that has the static method, in the same order as for constants and static
    // variables (issue #1527)
    return parseFindClassWithMember(cname, [mname, class_ctx, method](QoreClass* qc) -> bool {
        // private methods only of a class that the context has private access to
        const qore_class_private* ctx = class_ctx
                && qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)
            ? class_ctx : nullptr;
        const QoreMethod* m = qore_class_private::get(*qc)->parseFindStaticMethod(mname, ctx);
        if (!m) {
            return false;
        }
        if (method) {
            *method = m;
        }
        return true;
    }, all_classes);
}

// called in 2nd stage of parsing to resolve constant references
QoreValue qore_root_ns_private::parseFindReferencedConstantValueIntern(const QoreProgramLocation* loc, const NamedScope& scname, const QoreTypeInfo*& typeInfo, bool& found, bool error) {
    assert(!found);
    if (scname.size() == 1) {
        QoreValue rv = parseFindConstantValueIntern(loc, scname.ostr, typeInfo, found, error);
        return found ? rv.refSelf() : QoreValue();
    }

    QoreValue rv{};
    unsigned m = 0;

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, scname[0]);
        while (nmi.next()) {
            //printd(5, "qore_root_ns_private::parseFindConstantValueIntern(%s) ns: %p (%s)\n", nscope.ostr, nmi.get(), nmi.get()->name.c_str());
            rv = nmi.get()->parseMatchScopedConstantValue(scname, m, typeInfo, found, loc);
            if (found) {
                return rv.refSelf();
            }
        }
    }

    // look for a class constant if there are only 2 elements in the scope list
    if (scname.size() == 2) {
        rv = parseResolveClassConstantInAnyClass(loc, scname[0], scname.getIdentifier(), typeInfo, found);
        if (found) {
            return rv;
        }
    }

    if (!error)
        return QoreValue();

    if (m != (scname.size() - 1)) {
        parse_error(*loc, "cannot resolve namespace '%s' in constant reference '%s'", scname[m], scname.ostr);
    } else {
        QoreString err;
        err.sprintf("cannot find constant '%s' in any namespace '", scname.getIdentifier());
        for (unsigned i = 0; i < (scname.size() - 1); i++) {
            err.concat(scname[i]);
            if (i != (scname.size() - 2))
                err.concat("::");
        }
        err.concat("'");
        parse_error(*loc, err.getBuffer());
    }

    return QoreValue();
}

void qore_root_ns_private::parseAddHashDeclIntern(const QoreProgramLocation* loc, const NamedScope& name, TypedHashDecl* hd) {
    qore_ns_private* sns = parseResolveNamespace(loc, name);

    if (sns) {
        //printd(5, "qore_root_ns_private::parseAddHashDeclIntern() '%s' adding %s:%p to %s:%p\n", nscope.ostr, hd->getName(), parseAddHashDeclIntern, sns->name.c_str(), sns);
        // add to pending hashdecl map if add was successful
        if (!sns->parseAddPendingHashDecl(loc, hd)) {
            thdmap.update(hd->getName(), sns, hd);
        }
    } else {
        //printd(5, "qore_root_ns_private::parseAddHashDeclIntern() hashdecl '%s' not added: '%s' namespace not found\n", hd->getName(), nscope.ostr);
        typed_hash_decl_private::get(*hd)->deref();
    }
}

void qore_root_ns_private::parseAddEnumIntern(const QoreProgramLocation* loc, const NamedScope& name, QoreEnumDecl* ed) {
    qore_ns_private* sns = parseResolveNamespace(loc, name);

    if (sns) {
        // add to pending enum map if add was successful
        if (!sns->parseAddPendingEnum(loc, ed)) {
            edmap.update(ed->getName(), sns, ed);
        }
    } else {
        qore_enum_decl_private::get(*ed)->deref();
    }
}

// only called with RootNS
void qore_root_ns_private::parseAddClassIntern(const QoreProgramLocation* loc, const NamedScope& nscope, QoreClass* oc) {
    QORE_TRACE("qore_root_ns_private::parseAddClassIntern()");

    qore_ns_private* sns = parseResolveNamespace(loc, nscope);

    if (sns) {
        //printd(5, "qore_root_ns_private::parseAddClassIntern() '%s' adding %s:%p to %s:%p\n", nscope.ostr, oc->getName(), oc, sns->name.c_str(), sns);
        // add to pending class map if add was successful
        if (!sns->parseAddPendingClass(loc, oc))
            clmap.update(oc->getName(), sns, oc);
    } else {
        //printd(5, "qore_root_ns_private::parseAddClassIntern() class '%s' not added: '%s' namespace not found\n", oc->getName(), nscope.ostr);
        // release the class pointer (handle) reference in case the class is a wrapper
        qore_class_private::derefClass(*oc, true, false, true);
    }
}

void qore_root_ns_private::addConstant(qore_ns_private& ns, const char* cname, QoreValue val, const QoreTypeInfo* typeInfo) {
   cnemap_t::iterator i = ns.constant.add(cname, val, typeInfo);
   if (i == ns.constant.end())
      return;

   cnmap.update(i->first, &ns, i->second);
}

void qore_root_ns_private::parseAddConstantIntern(const QoreProgramLocation* loc, QoreNamespace& ns,
        const NamedScope& name, QoreValue value, bool cpub, const QoreTypeInfo* typeInfo,
        QoreParseTypeInfo* parseTypeInfo) {
    ValueHolder vh(value, 0);

    QoreNamespace* sns = ns.priv->resolveNameScope(loc, name);
    if (!sns) {
        delete parseTypeInfo;
        return;
    }

    const char* cname = name.get(name.size() - 1);
    cnemap_t::iterator i = sns->priv->parseAddConstant(loc, cname, vh.release(), cpub, typeInfo, parseTypeInfo);
    if (i == sns->priv->constant.end())
        return;

    cnmap.update(i->first, sns->priv, i->second);
}

qore_ns_private* qore_root_ns_private::parseResolveNamespaceIntern(const QoreProgramLocation* loc, const NamedScope& nscope, qore_ns_private* sns) {
    assert(nscope.size() > 1);

    unsigned match = 0;

    // try to check in current namespace first
    if (sns) {
        QoreNamespace* tns = sns->parseFindLocalNamespace(nscope[0]);
        if (tns && (tns = tns->priv->parseMatchNamespace(nscope, match)))
            return tns->priv;
    }

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            QoreNamespace* tns = nmi.get()->parseMatchNamespace(nscope, match);
            if (tns)
                return tns->priv;
        }
    }

    parse_error(*loc, "cannot resolve namespace '%s' in '%s'", nscope[match], nscope.ostr);
    return nullptr;
}

qore_ns_private* qore_root_ns_private::parseResolveNamespace(const QoreProgramLocation* loc, const NamedScope& n, qore_ns_private* sns) {
    if (n.size() == 1)
        return sns ? sns : this;

    return parseResolveNamespaceIntern(loc, n, sns);
}

qore_ns_private* qore_root_ns_private::parseResolveNamespace(const QoreProgramLocation* loc, const NamedScope& nscope) {
    if (nscope.size() == 1)
        return this;

    return parseResolveNamespaceIntern(loc, nscope, parse_get_ns());
}

Var* qore_root_ns_private::runtimeFindGlobalVar(const NamedScope& name, const qore_ns_private*& ns) const {
    RuntimeNamespaceReadLocker rnl(*this);
    assert(name.size() > 1);

    ConstNamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        Var* v;
        if ((v = nmi.get()->runtimeMatchGlobalVar(name, ns)))
            return v;
    }

    return nullptr;
}

const ConstantEntry* qore_root_ns_private::runtimeFindNamespaceConstant(const NamedScope& name, const qore_ns_private*& cns) const {
    RuntimeNamespaceReadLocker rnl(*this);
    assert(name.size() > 1);

    ConstNamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        const ConstantEntry* ce;
        if ((ce = nmi.get()->runtimeMatchNamespaceConstant(name, cns)))
            return ce;
    }

    return nullptr;
}

const QoreClass* qore_root_ns_private::runtimeFindClassIntern(const NamedScope& name, const qore_ns_private*& ns) const {
    RuntimeNamespaceReadLocker rnl(*this);
    assert(name.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    const QoreClass* c = nullptr;
    ConstNamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        if ((c = nmi.get()->runtimeMatchClass(name, ns)))
            return c;
    }

    return nullptr;
}

//! Returns the declaration that \a find finds in the namespace of exactly the given path, or nullptr if there is none
/** The path of a type with type arguments is not the path of a declaration
*/
template <typename Find>
static auto find_declaration_by_path(RootQoreNamespace& rns, const char* path, const qore_ns_private*& ns, Find find)
        -> decltype(find(*qore_ns_private::get(rns), path)) {
    if (path[0] == ':' && path[1] == ':') {
        path += 2;
    }
    if (!*path || strchr(path, '<')) {
        return nullptr;
    }
    qore_ns_private* current = qore_ns_private::get(rns);
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(qore_root_ns_private::get(rns));
    unsigned count = 0;
    while (const char* sep = strstr(path, "::")) {
        if (++count % 100 == 0 && qore_check_cancel(nullptr, "namespace path lookup")) {
            return nullptr;
        }
        QoreNamespace* child = current->nsl.find(std::string(path, sep - path));
        if (!child) {
            return nullptr;
        }
        current = qore_ns_private::get(*child);
        path = sep + 2;
    }
    auto rv = find(*current, path);
    if (rv) {
        ns = current;
    }
    return rv;
}

static Var* find_global_var_by_path(RootQoreNamespace& rns, const char* path, const qore_ns_private*& ns) {
    return find_declaration_by_path(rns, path, ns, [](qore_ns_private& n, const char* name) -> Var* {
        return n.var_list.runtimeFindVar(name);
    });
}

Var* qore_root_ns_private::runtimeFindGlobalVarOrConstant(RootQoreNamespace& rns, const char* path,
        const ConstantEntry*& ce) {
    ce = nullptr;
    const qore_ns_private* ns = nullptr;
    if (Var* var = find_global_var_by_path(rns, path, ns)) {
        return var;
    }
    ce = find_declaration_by_path(rns, path, ns, [](qore_ns_private& n, const char* name) -> const ConstantEntry* {
        return n.constant.findEntry(name);
    });
    return ce ? nullptr : runtimeFindGlobalVar(rns, path, ns, LexicalSemanticPolicy{});
}

Var* qore_root_ns_private::runtimeFindGlobalVarByPath(RootQoreNamespace& rns, const char* path,
        const qore_ns_private*& ns) {
    if (Var* var = find_global_var_by_path(rns, path, ns)) {
        return var;
    }
    return runtimeFindGlobalVar(rns, path, ns, LexicalSemanticPolicy{});
}

const QoreClass* qore_root_ns_private::runtimeFindClassByPath(RootQoreNamespace& rns, const char* path,
        const qore_ns_private*& ns) {
    if (const QoreClass* qc = find_declaration_by_path(rns, path, ns,
            [](qore_ns_private& n, const char* name) -> const QoreClass* {
                return n.classList.find(name);
            })) {
        return qc;
    }
    return runtimeFindClass(rns, path, ns, LexicalSemanticPolicy{});
}

const TypedHashDecl* qore_root_ns_private::runtimeFindHashDeclByPath(RootQoreNamespace& rns, const char* path,
        const qore_ns_private*& ns) {
    if (const TypedHashDecl* hd = find_declaration_by_path(rns, path, ns,
            [](qore_ns_private& n, const char* name) -> const TypedHashDecl* {
                return n.hashDeclList.find(name);
            })) {
        return hd;
    }
    return runtimeFindHashDecl(rns, path, ns, LexicalSemanticPolicy{});
}

const QoreEnumDecl* qore_root_ns_private::runtimeFindEnumByPath(RootQoreNamespace& rns, const char* path,
        const qore_ns_private*& ns) {
    if (const QoreEnumDecl* ed = find_declaration_by_path(rns, path, ns,
            [](qore_ns_private& n, const char* name) -> const QoreEnumDecl* {
                return n.enumList.find(name);
            })) {
        return ed;
    }
    return runtimeFindEnum(rns, path, ns, LexicalSemanticPolicy{});
}

class_vec_t qore_root_ns_private::runtimeFindAllClassesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    class_vec_t class_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return class_vec;
    }

    for (auto& i : clmap) {
        const qore_class_private* qc = qore_class_private::get(*i.second.obj);
        if (re.exec(qc->name.c_str(), qc->name.size())) {
            class_vec.push_back(i.second.obj);
        }
    }

    return class_vec;
}

hashdecl_vec_t qore_root_ns_private::runtimeFindAllHashDeclsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    hashdecl_vec_t hashdecl_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return hashdecl_vec;
    }

    for (auto& i : thdmap) {
        const typed_hash_decl_private* th = typed_hash_decl_private::get(*i.second.obj);
        const std::string& name = th->getNameStr();
        if (re.exec(name.c_str(), name.size())) {
            hashdecl_vec.push_back(hashdecl_vec_t::value_type(i.second.obj, i.second.ns->ns));
        }
    }

    return hashdecl_vec;
}

func_vec_t qore_root_ns_private::runtimeFindAllFunctionsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    func_vec_t func_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return func_vec;
    }

    for (auto& i : fmap) {
        const char* name = i.second.obj->getName();
        size_t len = strlen(name);
        if (re.exec(name, len)) {
            func_vec.push_back(reinterpret_cast<const QoreExternalFunction*>(i.second.obj->getFunction()));
        }
    }

    return func_vec;
}

func_ns_vec_t qore_root_ns_private::runtimeFindAllFunctionsRegexNs(const QoreString& pattern, int re_opts,
        ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    func_ns_vec_t func_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return func_vec;
    }

    for (auto& i : fmap) {
        const char* name = i.second.obj->getName();
        size_t len = strlen(name);
        if (re.exec(name, len)) {
            func_vec.push_back(std::make_pair(reinterpret_cast<const QoreExternalFunction*>(
                i.second.obj->getFunction()), i.second.obj->getNamespace()->ns));
        }
    }

    return func_vec;
}

ns_vec_t qore_root_ns_private::runtimeFindAllNamespacesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    ns_vec_t ns_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return ns_vec;
    }

    ConstAllNamespacesIterator i(nsmap);
    while (i.next()) {
        const qore_ns_private* ns = i.get()->priv;
        if (re.exec(ns->name.c_str(), ns->name.size())) {
            ns_vec.push_back(i.get());
        }
    }

    return ns_vec;
}

gvar_vec_t qore_root_ns_private::runtimeFindAllGlobalVarsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    gvar_vec_t gvar_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return gvar_vec;
    }

    for (auto& i : varmap) {
        Var* v = i.second.obj;
        const std::string& name = v->getNameStr();
        if (re.exec(name.c_str(), name.size())) {
            gvar_vec.push_back(gvar_vec_t::value_type(reinterpret_cast<const QoreExternalGlobalVar*>(v), i.second.ns->ns));
        }
    }

    return gvar_vec;
}

const_vec_t qore_root_ns_private::runtimeFindAllNamespaceConstantsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    RuntimeNamespaceReadLocker rnl(*this);
    const_vec_t const_vec;

    QoreRegex re(pattern, re_opts, xsink);
    if (*xsink) {
        return const_vec;
    }

    for (auto& i : cnmap) {
        const ConstantEntry* ce = i.second.obj;
        if (re.exec(ce->name.c_str(), ce->name.size())) {
            const_vec.push_back(const_vec_t::value_type(reinterpret_cast<const QoreExternalConstant*>(ce), i.second.ns->ns));
        }
    }

    return const_vec;
}

const TypedHashDecl* qore_root_ns_private::runtimeFindHashDeclIntern(const NamedScope& name, const qore_ns_private*& ns) {
    RuntimeNamespaceReadLocker rnl(*this);
    if (name.size() == 1)
        return runtimeFindHashDeclIntern(name.ostr, ns);

    // iterate all namespaces with the initial name and look for the match
    const TypedHashDecl* c = nullptr;
    NamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        if ((c = nmi.get()->runtimeMatchHashDecl(name, ns)))
            return c;
    }

    return nullptr;
}

const QoreEnumDecl* qore_root_ns_private::runtimeFindEnumIntern(const NamedScope& name, const qore_ns_private*& ns) {
    RuntimeNamespaceReadLocker rnl(*this);
    if (name.size() == 1) {
        return runtimeFindEnumIntern(name.ostr, ns);
    }

    // iterate all namespaces with the initial name and look for the match
    const QoreEnumDecl* e = nullptr;
    NamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        if ((e = nmi.get()->runtimeMatchEnum(name, ns))) {
            return e;
        }
    }

    return nullptr;
}

const FunctionEntry* qore_root_ns_private::runtimeFindFunctionEntryIntern(const NamedScope& name) {
    RuntimeNamespaceReadLocker rnl(*this);
    assert(name.size() > 1);

    // iterate all namespaces with the initial name and look for the match
    const FunctionEntry* f = nullptr;
    NamespaceMapIterator nmi(nsmap, name.get(0));
    while (nmi.next()) {
        if ((f = nmi.get()->runtimeMatchFunctionEntry(name)))
            return f;
    }

    return nullptr;
}

const FunctionEntry* qore_root_ns_private::parseResolveFunctionEntryIntern(const NamedScope& nscope) {
    assert(nscope.size() > 1);

    const FunctionEntry* f = nullptr;
    unsigned match = 0;

    {
        // try to check in current namespace first
        qore_ns_private* nscx = parse_get_ns();
        if (nscx) {
            QoreNamespace* ns = nscx->parseFindLocalNamespace(nscope[0]);
            if (ns && (f = ns->priv->parseMatchFunctionEntry(nscope, match)))
                return f;
        }
    }

    // iterate all namespaces with the initial name and look for the match
    {
        NamespaceMapIterator nmi(nsmap, nscope[0]);
        while (nmi.next()) {
            if ((f = nmi.get()->parseMatchFunctionEntry(nscope, match)))
                return f;
        }
    }

    return nullptr;
}

void qore_root_ns_private::parseWarnAmbiguousFunctionCall(const QoreProgramLocation* loc, const char* fname,
        const FunctionEntry* resolved) const {
    assert(loc);
    assert(fname);
    assert(resolved);

    if (parse_check_parse_option(PO_IN_MODULE)) {
        return;
    }

    const qore_ns_private* resolved_ns = resolved->getNamespace();
    if (!parse_check_parse_option(PO_BROKEN_NAMESPACE_RESOLUTION)) {
        const qore_ns_private* qore_ns = getQore();
        if (resolved_ns && qore_ns) {
            for (const qore_ns_private* cur = resolved_ns; cur; cur = cur->parent) {
                if (cur == qore_ns) {
                    return;
                }
            }
        }
    }
    qore_ns_private* nscx = parse_get_ns();
    if (nscx && resolved_ns && nscx == resolved_ns) {
        return;
    }

    std::vector<std::string> match_paths;
    ConstAllNamespacesIterator nsi(nsmap);
    while (nsi.next()) {
        const QoreNamespace* ns = nsi.get();
        if (!ns) {
            continue;
        }
        const qore_ns_private* ns_priv = qore_ns_private::get(*ns);
        if (!ns_priv->func_list.findNode(fname)) {
            continue;
        }
        std::string path;
        ns_priv->getPath(path, false, true);
        match_paths.push_back(path);
    }

    if (match_paths.size() <= 1) {
        return;
    }

    std::string resolved_path;
    if (resolved_ns) {
        resolved_ns->getPath(resolved_path, false, true);
    }

    std::sort(match_paths.begin(), match_paths.end());
    QoreString matches;
    for (size_t i = 0; i < match_paths.size(); ++i) {
        if (i) {
            matches.concat(", ");
        }
        matches.sprintf("'%s%s()'", match_paths[i].c_str(), fname);
    }

    QoreStringNode* desc = new QoreStringNode;
    if (!resolved_path.empty()) {
        desc->sprintf("call to function '%s()' is ambiguous; matches: %s; resolved to '%s%s()'; use a "
            "fully-qualified namespace path in the call or rename the object to remove ambiguity", fname,
            matches.c_str(), resolved_path.c_str(), fname);
    } else {
        desc->sprintf("call to function '%s()' is ambiguous; matches: %s; use a fully-qualified namespace path in "
            "the call or rename the object to remove ambiguity", fname, matches.c_str());
    }

    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_AMBIGUOUS_CALL_RESOLUTION,
        "AMBIGUOUS-CALL-RESOLUTION", desc);
}

bool qore_root_ns_private::parseShadowWarningEnabled(const qore_ns_private* declaring_ns) {
    // the check searches the Qore namespace: it is made only if the warning will be raised
    if (!declaring_ns || !(qore_program_private::getParseWarningMask(*getProgram()) & QP_WARN_LANGUAGE_TRAPS)
            || parse_check_parse_option(PO_IN_MODULE) || useBrokenNamespaceResolutionParse()) {
        return false;
    }
    const qore_ns_private* qore_ns = getQore();
    if (!qore_ns) {
        return false;
    }
    // a namespace block that is parsed is not attached to the root: it is the Qore namespace's own if it has its name
    // and is declared at the top level, as are the namespaces inside it
    for (const qore_ns_private* cur = declaring_ns; cur; cur = cur->parent) {
        if (cur == qore_ns || (cur->name == "Qore" && (!cur->parent || cur->parent == this))) {
            return false;
        }
    }
    return true;
}

void qore_root_ns_private::parseWarnShadowedByQoreSymbol(const QoreProgramLocation* loc, const char* kind,
        const char* name, const qore_ns_private* declaring_ns, const qore_ns_private* qore_symbol_ns) {
    assert(loc);
    assert(kind);
    assert(name);
    assert(declaring_ns);

    const bool is_function = !strcmp(kind, "function");
    // a constant is found first in the namespace of the code that uses it (see parseResolveBarewordIntern())
    const bool is_constant = !strcmp(kind, "constant");
    const char* suffix = is_function ? "()" : "";

    std::string declared_path;
    declaring_ns->getPath(declared_path, false, true);
    std::string qore_path;
    if (qore_symbol_ns) {
        qore_symbol_ns->getPath(qore_path, false, true);
    } else {
        qore_path = "Qore::";
    }
    // the paths end with '::' or are empty for the root namespace
    std::string declared_name = (declared_path.empty() ? std::string("::") : declared_path) + name + suffix;
    std::string qore_name = qore_path + name + suffix;

    QoreDiagnosticMetadata metadata("USER-SYMBOL-SHADOWED-BY-QORE", is_constant
        ? "unqualified resolution of a constant's name selects the constant of the Qore namespace first in "
            "the code of other namespaces than the one that declares a constant with the same name"
        : "unqualified resolution of a name selects the symbol of the Qore namespace first, so the symbol that the "
            "program declares with the same name is reached only through a namespace path");
    metadata.addFact("kind", kind);
    metadata.addFact("name", name);
    metadata.addFact("declared", declared_name.c_str());
    metadata.addFact("shadowedBy", qore_name.c_str());
    metadata.addSuggestion(declared_name.c_str());
    metadata.addFix("use the symbol with its namespace path, or rename it", "review-required");

    QoreStringNode* desc = is_constant
        ? new QoreStringNodeMaker("constant '%s' declared in namespace '%s' is not reachable by an unqualified "
            "reference in the code of other namespaces: unqualified resolution selects '%s' first there; "
            "use '%s' or rename it", name,
            declared_path.empty() ? "::" : declared_path.c_str(), qore_name.c_str(), declared_name.c_str())
        : new QoreStringNodeMaker("%s '%s' declared in namespace '%s' is not reachable by an unqualified %s: "
            "unqualified resolution selects '%s' first; %s '%s' or rename it", kind, name,
            declared_path.empty() ? "::" : declared_path.c_str(), is_function ? "call" : "reference",
            qore_name.c_str(), is_function ? "call it as" : "use", declared_name.c_str());
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc,
        metadata);
}

void qore_root_ns_private::parseWarnShadowedByQoreFunction(const QoreProgramLocation* loc, const char* fname,
        const qore_ns_private* declaring_ns, const FunctionEntry* declared) {
    assert(loc);
    assert(fname);
    if (!parseShadowWarningEnabled(declaring_ns)) {
        return;
    }
    const FunctionEntry* qore_fe = parseFindQoreFunctionEntryIntern(fname);
    if (!qore_fe || qore_fe == declared) {
        return;
    }
    parseWarnShadowedByQoreSymbol(loc, "function", fname, declaring_ns, qore_fe->getNamespace());
}

void qore_root_ns_private::parseCheckClassShadowedByQore(const QoreProgramLocation* loc, const QoreClass* oc,
        const qore_ns_private* declaring_ns) {
    if (!parseShadowWarningEnabled(declaring_ns)) {
        return;
    }
    const QoreClass* qc = parseFindQoreClassIntern(oc->getName());
    if (qc && qc != oc) {
        parseWarnShadowedByQoreSymbol(loc, "class", oc->getName(), declaring_ns,
            qore_class_private::get(*qc)->getDeclaringNamespace());
    }
}

void qore_root_ns_private::parseCheckConstantShadowedByQore(const QoreProgramLocation* loc, const char* cname,
        const qore_ns_private* declaring_ns) {
    if (!parseShadowWarningEnabled(declaring_ns)) {
        return;
    }
    qore_ns_private* qns = nullptr;
    if (parseFindQoreConstantEntryIntern(cname, qns)) {
        parseWarnShadowedByQoreSymbol(loc, "constant", cname, declaring_ns, qns);
    }
}

void qore_root_ns_private::parseCheckHashDeclShadowedByQore(const QoreProgramLocation* loc, const TypedHashDecl* hd,
        const qore_ns_private* declaring_ns) {
    if (!parseShadowWarningEnabled(declaring_ns)) {
        return;
    }
    const TypedHashDecl* qhd = parseFindQoreHashDeclIntern(hd->getName());
    if (qhd && qhd != hd) {
        parseWarnShadowedByQoreSymbol(loc, "hashdecl", hd->getName(), declaring_ns,
            typed_hash_decl_private::get(*qhd)->getNamespace());
    }
}

void qore_root_ns_private::parseCheckTypedefShadowedByQore(const QoreProgramLocation* loc, const char* name,
        const qore_ns_private* declaring_ns) {
    const qore_ns_private* qore_ns = getQore();
    if (!qore_ns || isUnderQoreNamespace(declaring_ns, qore_ns)) {
        return;
    }
    const qore_ns_private* qns = nullptr;
    if (parseFindQoreTypedefIntern(name, &qns)) {
        // The declaration enabled this warning, even if a later directive disabled it.
        ParseWarnOptions opts = qore_program_private::getParseWarnOptions(getProgram());
        opts.warn_mask |= QP_WARN_LANGUAGE_TRAPS;
        ParseWarnHelper wh(opts);
        parseWarnShadowedByQoreSymbol(loc, "typedef", name, declaring_ns, qns);
    }
}

void qore_root_ns_private::parseCheckGlobalVarShadowedByQore(const QoreProgramLocation* loc, const char* vname,
        const qore_ns_private* declaring_ns) {
    if (!parseShadowWarningEnabled(declaring_ns)) {
        return;
    }
    if (parseFindQoreGlobalVarIntern(vname)) {
        parseWarnShadowedByQoreSymbol(loc, "global variable", vname, declaring_ns, nullptr);
    }
}

AbstractCallReferenceNode* qore_root_ns_private::parseResolveCallReferenceIntern(
        UnresolvedProgramCallReferenceNode* fr) {
    char* fname = fr->str;

    FunctionEntry* fe = parseFindFunctionEntryIntern(fname);
    if (fe) {
        if (parse_check_parse_option(PO_REQUIRE_TYPES)) {
            parseWarnAmbiguousFunctionCall(fr->loc, fname, fe);
        }
        // check parse options to see if access is allowed
        const int64 fdom = fe->getFunction()->parseGetUniqueFunctionality();
        QoreParseOptions denied = qore_program_private::parseDeniedDomains(getProgram(), fdom,
            fe->getFunction()->parseGetUniqueDeclaredDomain(), fe->getFunction()->parseGetUniqueImpliedDomain());
        if (!denied) {
            ResolvedCallReferenceNode* ref = fe->makeCallReference(fr->loc);
            // the explicit type arguments of \f<T>() instantiate the function when the reference is called
            if (!fr->explicit_parse_type_args.empty()) {
                std::vector<const QoreTypeInfo*> type_args;
                if (!qore_resolve_call_reference_type_args(fr->explicit_parse_type_args, fr->loc, type_args)) {
                    if (LocalFunctionCallReferenceNode* lfr = dynamic_cast<LocalFunctionCallReferenceNode*>(ref)) {
                        lfr->setExplicitTypeArgs(std::move(type_args));
                    }
                }
            }
            // the caller replaces the unresolved reference with the one returned
            fr->deref();
            return ref;
        }
        parse_error(*fr->loc, "parse options do not allow access to function '%s'; functional domain: %s%s", fname,
            qore_describe_source_domains(denied.getLo()).c_str(),
            qore_uncontrolled_api_denial_note(denied.getLo() & ~fdom).c_str());
    } else { // cannot find function, throw exception
        parse_error(*fr->loc, "reference to function '%s()' cannot be resolved", fname);
    }

    return fr;
}

static void get_params(const QoreListNode* params, QoreString& desc) {
    ConstListIterator li(params);
    while (li.next()) {
        QoreValue v = li.getValue();
        if (v.getType() != NT_STRING) {
            desc.concat("<unknown>");
        }
        else {
            QoreStringValueHelper str(v);
            desc.concat(str->c_str());
        }
        if (!li.last())
            desc.concat(", ");
    }
}

const AbstractQoreFunctionVariant* qore_root_ns_private::runtimeFindCall(const char* name, const QoreListNode* params, ExceptionSink* xsink) {
    RuntimeNamespaceReadLocker rnl(*this);
    // function or method
    const QoreFunction* qf = nullptr;

    // class context
    const QoreClass* qc = nullptr;

    // resolve call to function or method
    if (!strstr(name, "::")) {
        {
            const FunctionEntry* fe = runtimeFindFunctionEntryIntern(name);
            if (fe) {
                qf = fe->getFunction();
            }
        }

        if (!qf) {
            QoreStringNode* desc = new QoreStringNodeMaker("function call \"%s(", name);
            get_params(params, *desc);
            desc->concat(")\" cannot be resolved to any accessible function");
            xsink->raiseException("FIND-CALL-ERROR", desc);
            return nullptr;
        }
    } else {
        const QoreMethod* method = nullptr;

        NamedScope scope(name);
        qc = runtimeFindScopedClassWithMethod(scope);
        //printd(5, "qore_root_ns_private::runtimeFindCall() '%s' qc: %p\n", scope.ostr, qc);
        if (qc) {
            method = qore_class_private::get(*qc)->runtimeFindAnyCommittedMethod(scope.getIdentifier());
            //printd(5, "qore_root_ns_private::runtimeFindCall() '%s' qc: %p '%s' -> %p\n", scope.ostr, qc, scope.getIdentifier(), method);
            if (method)
                qf = qore_method_private::get(*method)->getFunction();
            else
                qc = nullptr;
        }

        if (!method) {
            // see if this is a function call to a function defined in a namespace
            {
                const FunctionEntry* fe = runtimeFindFunctionEntryIntern(scope);
                if (fe) {
                    qf = fe->getFunction();
                }
            }

            if (!qf) {
                QoreStringNode* desc = new QoreStringNodeMaker("scoped call \"%s(", name);
                get_params(params, *desc);
                desc->concat(")\" cannot be resolved to any accessible function or class method");
                xsink->raiseException("FIND-CALL-ERROR", desc);
                return nullptr;
            }
        }
    }

    assert(qf);

    // convert params to real param list
    type_vec_t tvec;
    if (params && !params->empty()) {
        // resolve types
        tvec.reserve(params->size());
        ConstListIterator li(params);
        while (li.next()) {
            QoreValue v = li.getValue();
            if (v.getType() != NT_STRING) {
                xsink->raiseException("FIND-CALL-ERROR", "call \"%s()\" parameter %lu given as type \"%s\"; " \
                    "expecting \"string\"", name, li.index() + 1, v.getTypeName());
                return nullptr;
            }
            // get string value for type
            QoreStringValueHelper tname(v);
            // issue #2601: ensure that the string is not empty (client error)
            if (tname->empty()) {
                xsink->raiseException("FIND-CALL-ERROR", "call \"%s()\" parameter %lu is an empty string", name,
                    li.index() + 1);
                return nullptr;
            }
            // look up type from string
            const QoreTypeInfo* ti = qore_get_type_from_string_intern(tname->c_str());
            if (!ti) {
                xsink->raiseException("FIND-CALL-ERROR", "call \"%s()\" parameter %lu \"%s\" cannot be " \
                    "resolved to a known type%s", name, li.index() + 1, qore_get_type_text_shown(tname->c_str()).c_str(),
                    qore_get_type_text_reason(tname->c_str()).c_str());
                return nullptr;
            }
            tvec.push_back(ti);
        }
    }

    return qf->runtimeFindExactVariant(xsink, tvec, qc ? qore_class_private::get(*qc) : nullptr);
}

QoreListNode* qore_root_ns_private::runtimeFindCallVariants(const char* name, ExceptionSink* xsink) {
    RuntimeNamespaceReadLocker rnl(*this);
    // function or method
    const QoreFunction* qf = nullptr;

    // class context
    const QoreClass* qc = nullptr;

    // resolve call to function or method
    if (!strstr(name, "::")) {
        const FunctionEntry* fe = runtimeFindFunctionEntryIntern(name);
        if (!fe)
            return nullptr;
        qf = fe->getFunction();
    } else {
        const QoreMethod* method = nullptr;

        NamedScope scope(name);
        qc = runtimeFindScopedClassWithMethod(scope);
        if (qc) {
            // issue #1865: find any method including special methods
            method = qore_class_private::get(*qc)->runtimeFindAnyCommittedMethod(scope.getIdentifier());
            //printd(5, "qore_root_ns_private::runtimeFindCallVariants() %s: qc: %p method: %p\n", scope.ostr, qc, method);
            if (method)
                qf = qore_method_private::get(*method)->getFunction();
            else
                qc = nullptr;
        }

        if (!method) {
            // see if this is a function call to a function defined in a namespace
            const FunctionEntry* fe = runtimeFindFunctionEntryIntern(scope);
            if (!fe)
                return nullptr;
            qf = fe->getFunction();
        }
    }

    assert(qf);
    return qf->runtimeGetCallVariants();
}

int qore_ns_private::parseInitGlobalVars() {
    int err;
    {
        // a name in the type of a variable refers to what it refers to in the namespace that declares the variable
        NamespaceParseContextHelper nspch(this);
        err = var_list.parseInit();
    }
    if (nsl.parseInitGlobalVars() && !err) {
        err = -1;
    }
    return err;
}

void qore_ns_private::clearConstants(ConstantReleaseList& l) {
    // clear constants
    constant.clear(l);
    // clear/finalize class constants
    classList.clearConstants(l);

    nsl.clearConstants(l);
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->clearConstants(l);
    }

    // clear properties
    AutoLocker al(kvlck);
    for (auto& i : kvmap) {
        if (i.second.needsRef()) {
            l.getValues().push(i.second, nullptr);
        }
    }
    kvmap.clear();
}

void qore_ns_private::releaseConstants(ExceptionSink* xsink) {
    // no code of the Program has run, so no destructor that a value runs reads a constant: the values are released
    // with their entries, as ConstantList::deleteAll() does, without the list of clearConstants(), which allocates
    // (qore#8772)
    constant.deleteAll(xsink);
    classList.clearConstants(xsink);
    for (auto& i : nsl.nsmap) {
        i.second->priv->releaseConstants(xsink);
    }
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->releaseConstants(xsink);
    }
    // the properties are taken under the lock and released without it
    kvmap_t kv;
    {
        AutoLocker al(kvlck);
        kv.swap(kvmap);
    }
    for (auto& i : kv) {
        i.second.discard(xsink);
    }
}

void qore_ns_private::countClassConstantHolds(class_const_holds_t& holds) const {
    classList.countConstantHolds(holds);
    nsl.countClassConstantHolds(holds);
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->countClassConstantHolds(holds);
    }
}

void qore_ns_private::collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const {
    constant.collectValues(l);
    classList.collectConstantValues(l, holds);
    nsl.collectConstantValues(l, holds);
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->collectConstantValues(l, holds);
    }
    // namespace properties are cleared with the constants
    AutoLocker al(kvlck);
    for (auto& i : kvmap) {
        if (i.second.needsRef()) {
            l.push_back(i.second);
        }
    }
}

void qore_ns_private::clearData(ExceptionSink* xsink) {
    // clear/finalize global variables
    var_list.clearAll(xsink);
    // clear/finalize static class vars
    classList.clear(xsink, getProgram());

    nsl.clearData(xsink);
    // by index, as a destructor can load a module, which can add a namespace to the list (qore#9792)
    for (size_t i = 0; i < retained_ns.size(); ++i) {
        retained_ns[i]->priv->clearData(xsink);
    }
}

/*
void qore_ns_private::deleteClearData(ExceptionSink* xsink) {
    // clear all constants
    constant.deleteAll(xsink);
    // clear all constants and static class vars
    classList.deleteClearData(xsink);
    // clear all user functions
    func_list.del();
    // delete all global variables
    var_list.deleteAll(xsink);

    // repeat for all subnamespaces
    nsl.deleteClearData(xsink);
}
*/

void qore_ns_private::setVarsReleased() {
    classList.setVarsReleased();
    nsl.setVarsReleased();
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->setVarsReleased();
    }
}

void qore_ns_private::markSourceClosed(const QoreProgram* pgm) {
    classList.markSourceClosed(pgm);
    nsl.markSourceClosed(pgm);
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->markSourceClosed(pgm);
    }
}

void qore_ns_private::deleteData(ExceptionSink* xsink) {
    // clear all constants
    constant.deleteAll(xsink);
    // clear all constants and static class vars
    classList.deleteClassData(getProgram(), xsink);
    // clear all user functions
    func_list.del();
    // delete all global variables
    var_list.deleteAll(xsink);

    // repeat for all subnamespaces
    nsl.deleteData(xsink);
    for (QoreNamespace* rns : retained_ns) {
        rns->priv->deleteData(xsink);
    }
}

int qore_ns_private::checkGlobalVarDecl(Var* v, const NamedScope& vname) {
    int err = 0;
    QoreParseOptions po = parse_get_parse_options();
    if ((po & PO_NO_GLOBAL_VARS) && v->isGlobal()) {
        parse_error(*v->getParseLocation(), "illegal reference to new global variable '%s' (conflicts with parse " \
            "option NO_GLOBAL_VARS)", vname.ostr);
        err = -1;
    }
    // thread-local storage in a user module is not thread control: a module that keeps per-thread state can be
    // loaded by code that may not control threads, and its source and AOT forms are treated the same way: an AOT
    // module image records its thread_local declarations (in its GLOBALS section), and loading it does not apply
    // this restriction either
    if ((po & PO_NO_THREAD_CONTROL) && v->isThreadLocal() && !(po & PO_IN_MODULE)) {
        parse_error(*v->getParseLocation(), "illegal reference to new thread_local variable '%s' (conflicts with parse " \
            "option NO_THREAD_CONTROL)", vname.ostr);
        if (!err) {
            err = -1;
        }
    }

    if (!v->hasTypeInfo() && (po & PO_REQUIRE_TYPES)) {
        parse_error(*v->getParseLocation(), "%s variable '%s' declared without type information, but parse " \
            "options require all declarations to have type information",
            v->isThreadLocal() ? "thread_local" : "global", vname.ostr);
        if (!err) {
            err = -1;
        }
    }

    if (!imported && !pub && v->isPublic() && (po & PO_IN_MODULE)) {
        qore_program_private::makeParseWarning(getProgram(), *v->getParseLocation(), QP_WARN_INVALID_OPERATION,
            "INVALID-OPERATION", "%s variable '%s::%s' is declared public but the enclosing namespace '%s::' " \
            "is not public", v->isThreadLocal() ? "thread_local" : "global", name.c_str(), v->getName(),
            name.c_str());
    }
    return err;
}

// static
int qore_ns_private::checkPublicThreadLocalDecl(const Var& v) {
    assert(v.isThreadLocal());
    assert(v.isPublic());
    if (!parse_check_parse_option(PO_IN_MODULE)) {
        return 0;
    }
    parseException(*v.getParseLocation(), "MODULE-PUBLIC-THREAD-LOCAL", "public thread_local variable '%s' cannot " \
        "be declared in a module: " QORE_MODULE_PUBLIC_THREAD_LOCAL_HELP, v.getName());
    return -1;
}

// static
void qore_ns_private::scanExportedThreadLocals(const qore_ns_private& mns, const std::string& path,
        std::string& list) {
    for (const auto& i : mns.var_list.vmap) {
        if (i.second->isUserPublic() && i.second->isThreadLocal()) {
            if (!list.empty()) {
                list += ", ";
            }
            list += "'" + path + i.first + "'";
        }
    }
    for (const auto& i : mns.nsl.nsmap) {
        if (isExportedNamespace(*i.second)) {
            scanExportedThreadLocals(*i.second->priv, path + i.first + "::", list);
        }
    }
}

void qore_ns_private::parseAddGlobalVarDecl(const QoreProgramLocation* loc, char* name, const QoreTypeInfo* typeInfo,
        QoreParseTypeInfo* parseTypeInfo, bool pub, qore_var_t type) {
    GVEntryBase e(loc, name, typeInfo, parseTypeInfo, type);
    if (RootQoreNamespace* root = getRootNS()) {
        // (the entry owns the name)
        root->rpriv->parseCheckGlobalVarShadowedByQore(loc, e.var->getName(), this);
    }
    if (pub) {
        e.var->setPublic();
        if (type == VT_THREAD_LOCAL) {
            checkPublicThreadLocalDecl(*e.var);
        }
    }
    pend_gvblist.push_back(e);
    //printd(5, "qore_ns_private::parseAddGlobalVarDecl() this: %p var: %p '%s' %d-%d\n", this, e.var, e.var->getName(), loc.start_line, loc.end_line);

    checkGlobalVarDecl(e.var, *e.name);
}

int qore_root_ns_private::parseInitDeclarationTypes() {
    // the typedefs declared in this parse are resolved first, each in the namespace that declares it, before the
    // declarations that use them: a use resolves a typedef in the context of the use otherwise, and a module would
    // export, and an AOT module would serialize, only the typedefs that it uses itself
    int err = qore_ns_private::parseInitTypedefs();
    // then the types of the global variables, each in the namespace that declares it, before any code that refers to
    // them is parse-initialized: the code reads the type of the variable, which would otherwise be unresolved, or be
    // resolved in the namespace of the code that refers to it first (qore#8047)
    if (qore_ns_private::parseInitGlobalVars() && !err) {
        err = -1;
    }
    // code also reads the types of the variables of refused declarations, which are in no namespace
    for (GVEntry& i : pend_gvlist) {
        NamespaceParseContextHelper nspch(i.ns);
        if (i.var->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

int qore_root_ns_private::parseInit() {
    // the typedefs and the types of the global variables have been resolved by parseInitDeclarationTypes()
    // the values and base types of the enums are set before any constant is initialized, as the type checks of the
    // initializers can read the base type of an enum; a constant that an enum value references is initialized when
    // it is (qore#9207)
    int err = qore_ns_private::parseInitEnums();
    // a redeclaration of an enum of another module must have its members and values, or the code of the parse would
    // use other values than the ones that it declares (qore#9159); its values are initialized and compared once the
    // enums of the parse are initialized, so that they are resolved with the declarations of the whole parse
    if (parseCheckEnumRedeclarationTree() && !err) {
        err = -1;
    }
    if (qore_ns_private::parseInitConstants() && !err) {
        err = -1;
    }
    if (qore_ns_private::parseInit() && !err) {
        err = -1;
    }
    // a redeclaration of a constant of another module must have its value, or the code of the parse would use another
    // value than the one that it declares (qore#9159); compared once every constant of the parse is initialized
    if (parseCheckConstantRedeclarationTree() && !err) {
        err = -1;
    }
    qore_ns_private::parseResolveAbstract();

    // the calls of methods that resolving the abstract methods can create are bound now (qore#7411)
    if (parseRunDeferredMethodBinds() && !err) {
        err = -1;
    }

    parseCheckDeferredAbstractNew();

    parseResolveClassMembers();
    return err;
}

bool qore_root_ns_private::parseResolveGlobalVarsAndClassHierarchiesIntern() {
    bool ok = addGlobalVars(*this);

    for (gvlist_t::iterator i = pend_gvlist.begin(), e = pend_gvlist.end(); i != e; ++i) {
        // resolve namespace
        const NamedScope& n = *((*i).name);

        const QoreProgramLocation* loc = (*i).var->getParseLocation();

        // find the namespace
        qore_ns_private* tns = parseResolveNamespace(loc, n, (*i).ns);
        if (!tns)
            continue;

        Var* v = tns->var_list.parseFindVar(n.getIdentifier());
        if (v) {
            QoreString locstr;
            v->getParseLocation()->toString(locstr);
            parse_error(*loc, "global variable '%s::%s' has been %s this Program object multiple times (last "
                "detinition at %s)",
                tns->name.c_str(), n.getIdentifier(), v->isRef() ? "imported into" : "declared in", locstr.c_str());
            if (ok) {
                ok = false;
            }
            continue;
        }

        v = (*i).takeVar();
        //printd(5, "qore_root_ns_private::parseResolveGlobalVarsAndClassHierarchiesIntern() resolved '%s::%s' "
        //    "('%s') %p ns\n", tns->name.c_str(), n.getIdentifier(), n.ostr, v);
        tns->var_list.parseAdd(v);
        if (v->isUserPublic()) {
            tns->markMayHaveUserExports();
        }
        // track the new variable name for rollback support
        tns->pending_var_names.push_back(v->getName());
        varmap.update(v->getName(), tns, v);
    }

    // the code of a refused declaration refers to its variable, and the parse of the code goes on after the error: the
    // refused declarations stay in the list with their variables until the rollback has ended the parse
    // (moved to the front in place: nothing is allocated, so that each entry always has one owner)
    size_t refused = 0;
    for (GVEntry& i : pend_gvlist) {
        if (!i.var) {
            i.clear();
            continue;
        }
        GVEntry& target = pend_gvlist[refused++];
        std::swap(target.name, i.name);
        std::swap(target.var, i.var);
        std::swap(target.ns, i.ns);
    }
    while (pend_gvlist.size() > refused) {
        pend_gvlist.pop_back();
    }

    if (ok) {
        parseResolveHierarchy();
    }

    return ok;
}

Var* qore_root_ns_private::parseAddResolvedGlobalVarDefIntern(const QoreProgramLocation* loc, const NamedScope& vname,
        const QoreTypeInfo* typeInfo, qore_var_t type) {
    Var* v = new Var(loc, vname.getIdentifier(), typeInfo, false, type == VT_THREAD_LOCAL);
    v->assignModule();
    // a variable declared with a plain name is in the root namespace
    if (vname.size() == 1) {
        parseCheckGlobalVarShadowedByQore(loc, vname.getIdentifier(), this);
    }
    pend_gvlist.push_back(GVEntry(this, vname, v));

    checkGlobalVarDecl(v, vname);
    return v;
}

void qore_root_ns_private::parseCheckDiscardedGlobalVarDefIntern(const QoreProgramLocation* loc,
        const NamedScope& vname, bool has_type, qore_var_t type, bool pub, bool check_decl) {
    // a variable that is only checked: it is not added to the namespace and is released here; only whether it has a
    // type matters for the checks, so a declared type is given as "any"
    struct VarHolder {
        Var* v;
        ~VarHolder() {
            v->deref(nullptr);
        }
    } holder{new Var(loc, vname.getIdentifier(), has_type ? anyTypeInfo : nullptr, false,
        type == VT_THREAD_LOCAL)};
    Var* v = holder.v;
    if (check_decl) {
        if (vname.size() == 1) {
            parseCheckGlobalVarShadowedByQore(loc, vname.getIdentifier(), this);
        }
        checkGlobalVarDecl(v, vname);
    }
    // as when a declaration is made public (VarRefNode::setPublic())
    if (pub) {
        v->setPublic();
        if (type == VT_THREAD_LOCAL) {
            checkPublicThreadLocalDecl(*v);
        }
    }
}

Var* qore_root_ns_private::parseAddGlobalVarDefIntern(const QoreProgramLocation* loc, const NamedScope& vname,
        QoreParseTypeInfo* typeInfo, qore_var_t type) {
    Var* v = new Var(loc, vname.getIdentifier(), typeInfo, type == VT_THREAD_LOCAL);
    v->assignModule();
    // a variable declared with a plain name is in the root namespace
    if (vname.size() == 1) {
        parseCheckGlobalVarShadowedByQore(loc, vname.getIdentifier(), this);
    }
    pend_gvlist.push_back(GVEntry(this, vname, v));

    checkGlobalVarDecl(v, vname);
    return v;
}

Var* qore_root_ns_private::parseCheckImplicitGlobalVarIntern(const QoreProgramLocation* loc, const NamedScope& vname,
        const QoreTypeInfo* typeInfo) {
    Var* rv;

    qore_ns_private* tns;
    if (vname.size() == 1) {
        rv = parseFindGlobalVarIntern(vname.ostr);
        // for backwards-compatibility, assume the root namespace for all unscoped global variables
        tns = this;
    } else {
        tns = parseResolveNamespace(loc, vname);
        if (!tns)
            tns = this;
        rv = tns->var_list.parseFindVar(vname.getIdentifier());
    }

    //printd(5, "qore_root_ns_private::parseCheckImplicitGlobalVar() this: %p '%s' rv: %p (omq: %p)\n", this,
    //  vname.ostr, rv, parseFindGlobalVarIntern("omq"));
    if (!rv) {
        // check for errors & warnings for implicit global variables
        QoreParseOptions po = parse_get_parse_options();

        // check if unflagged global vars are allowed
        if (po & PO_REQUIRE_OUR) {
            parseException(*loc, "UNDECLARED-GLOBAL-VARIABLE", "global variable '%s' must first be declared with " \
                "'our' (conflicts with parse option REQUIRE_OUR)", vname.ostr);
        } else if (po & PO_NO_GLOBAL_VARS) { // check if new global variables are allowed to be created at all
            parseException(*loc, "ILLEGAL-GLOBAL-VARIABLE", "illegal reference to new global variable '%s' " \
                "(conflicts with parse option NO_GLOBAL_VARS)", vname.ostr);
        } else {
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_UNDECLARED_VAR,
                "UNDECLARED-GLOBAL-VARIABLE", "global variable '%s' should be explicitly declared with 'our'",
                vname.ostr);
        }

        assert(!tns->var_list.parseFindVar(vname.getIdentifier()));
        // an expression adds nothing to its Program, not even until its parse ends: an implicit global variable in it
        // is a parse error (issue #6524).  The variable is in no namespace and no index: it is kept for the code that
        // refers to it until the expression's parse is rolled back
        if (qore_program_private::get(*getProgram())->expression_mode) {
            parse_error(*loc, "global variable '%s' cannot be declared in the code of an expression", vname.ostr);
            rv = new Var(loc, vname.getIdentifier(), typeInfo);
            pend_gvlist.push_back(GVEntry(tns, vname, rv));
            return rv;
        }
        rv = tns->var_list.parseCreatePendingVar(loc, vname.getIdentifier(), typeInfo);
        // track the new variable name for rollback support; also with an error above, as the variable is made then too,
        // but not in a closure that is committed already and initialized after its commit has cleared the names
        if (qore_program_private::get(*getProgram())->initializesPendingCode()) {
            tns->pending_var_names.push_back(rv->getName());
        }
        // the index names the namespace that the variable is in
        varmap.update(rv->getName(), tns, rv);
    } else
        rv->checkAssignType(loc, typeInfo);

    return rv;
}

void qore_root_ns_private::parseAddNamespaceIntern(QoreNamespace* nns) {
    qore_ns_private* ns = qore_ns_private::parseAddNamespace(nns);
    // issue #2735: do not reindex namespaces where parse errors have occurred
    if (!ns || qore_program_private::get(*getProgram())->parseExceptionRaised())
        return;

    // add all objects to the new (or assimilated) namespace

    //printd(5, "qore_root_ns_private::parseAddNamespaceIntern() this: %p ns: %p\n", this, ns);

    /*
    // take global variable decls
    for (unsigned i = 0; i < ns->pend_gvblist.size(); ++i) {
        //printd(5, "qore_root_ns_private::parseAddNamespaceIntern() merging global var decl '%s::%s' into the root list\n", ns->name.c_str(), ns->pend_gvblist[i].name->ostr);
        pend_gvlist.push_back(GVEntry(ns->pend_gvblist[i], ns));
    }
    ns->pend_gvblist.zero();
    */

    {
        QorePrivateNamespaceIterator qpni(ns);
        while (qpni.next())
            parseRebuildIndexes(qpni.get());
    }
}

int qore_ns_private::parseInitEnums() {
    NamespaceParseContextHelper nspch(this);
    int err = enumList.parseInit();
    if (nsl.parseInitEnums() && !err) {
        err = -1;
    }
    return err;
}

int qore_ns_private::parseInitConstants() {
   printd(5, "qore_ns_private::parseInitConstants() %s\n", name.c_str());

   NamespaceParseContextHelper nspch(this);

   // the enums have been initialized by parseInitEnums(), before any constant (qore#9207)

   // do 2nd stage parse initialization on new constants
   int err = constant.parseInit();
   if (nsl.parseInitConstants() && !err) {
       err = -1;
   }
   return err;
}

//! Returns the value of a constant that a parse can compare with another one, or nothing if it has no such value
/** @param ce the constant, initialized
    @param val the value, which the caller must release with \a xsink
    @param xsink for the release of the value; an exception that evaluating the constant raises is not left in it
    @param kept true for the constant that the namespace keeps (of a committed Program, or of an AOT module), whose
    value can be read by evaluating its reference; false for the redeclaration, whose value is accepted only if it
    needs no evaluation: its initializer is never run here, as it can have side effects

    @return true if \a val is the value of the constant
*/
static bool q_get_comparable_constant_value(const ConstantEntry& ce, QoreValue& val, ExceptionSink* xsink,
        bool kept) {
    // a constant whose initializer runs when the parse is committed has no value yet; its initializer must not run
    // here, as it can have side effects (it is not run at all if the redeclaration is refused)
    if (ce.hasDelayedInit()) {
        return false;
    }
    if (!ce.val.needsEval()) {
        // a placeholder of an AOT constant whose initializer has not run is not its value
        if (!ce.hasValue()) {
            return false;
        }
        val = ce.val.refSelf();
        return true;
    }
    // the value of a redeclaration that is still an expression (ex: when the parse has failed, its initializer is
    // not prepared for a delayed evaluation) is never evaluated here (qore#9159)
    if (!kept) {
        return false;
    }
    // a constant of a committed Program refers to its value; reading it does not run any initializer of the parse.
    // Reading the kept constant of an AOT module whose initializer has not run yet runs it, as any reference to the
    // constant at parse time does (RuntimeConstantRefNode::evalImpl())
    ExceptionSink eval_xsink;
    ValueEvalOptimizedRefHolder v(ce.val, &eval_xsink);
    if (eval_xsink) {
        // the value cannot be read now (ex: an AOT constant whose initializer has not run)
        eval_xsink.clear();
        return false;
    }
    val = v.takeReferencedValue();
    if (val.needsEval()) {
        val.discard(xsink);
        val.clear();
        return false;
    }
    return true;
}

//! How the values of a constant and of its redeclaration compare
enum class QoreConstantComparison {
    SAME,           //!< the same value
    OTHER,          //!< another value
    TOO_DEEP,       //!< the containers are nested too deeply to be compared
};

//! Maximum nesting of the containers of the values of a constant and of its redeclaration that are compared
static constexpr unsigned QORE_CONSTANT_COMPARISON_MAX_DEPTH = 256;

//! Compares the values of a constant and of its redeclaration
/** As the \c === operator compares them (the same type and value: the keys of a hash in any order, a date the same
    instant in any time zone, a string the same characters in any encoding, 0.0 and -0.0 the same), except that a
    float or a number that is not a number (\@nan\@) is the same as another one, also in a list or a hash, as the same
    declaration gives the same value (qore#9159)

    @param depth the nesting of the containers compared, which is bounded (QORE_CONSTANT_COMPARISON_MAX_DEPTH): deeper
    containers are not compared (QoreConstantComparison::TOO_DEEP)
*/
static QoreConstantComparison q_compare_constant_value(const QoreValue& l, const QoreValue& r, unsigned depth = 0) {
    qore_type_t t = l.getType();
    if (t != r.getType()) {
        return QoreConstantComparison::OTHER;
    }
    switch (t) {
        case NT_FLOAT: {
            double ld = l.getAsFloat();
            double rd = r.getAsFloat();
            if (std::isnan(ld) || std::isnan(rd)) {
                return std::isnan(ld) && std::isnan(rd) ? QoreConstantComparison::SAME : QoreConstantComparison::OTHER;
            }
            break;
        }
        case NT_NUMBER: {
            bool ln = l.get<const QoreNumberNode>()->nan();
            bool rn = r.get<const QoreNumberNode>()->nan();
            if (ln || rn) {
                return ln && rn ? QoreConstantComparison::SAME : QoreConstantComparison::OTHER;
            }
            break;
        }
        case NT_LIST: {
            if (depth >= QORE_CONSTANT_COMPARISON_MAX_DEPTH) {
                return QoreConstantComparison::TOO_DEEP;
            }
            const QoreListNode* ll = l.get<const QoreListNode>();
            const QoreListNode* rl = r.get<const QoreListNode>();
            if (ll->size() != rl->size()) {
                return QoreConstantComparison::OTHER;
            }
            for (size_t i = 0, e = ll->size(); i < e; ++i) {
                QoreConstantComparison rc = q_compare_constant_value(ll->retrieveEntry(i), rl->retrieveEntry(i),
                    depth + 1);
                if (rc != QoreConstantComparison::SAME) {
                    return rc;
                }
            }
            return QoreConstantComparison::SAME;
        }
        case NT_HASH: {
            if (depth >= QORE_CONSTANT_COMPARISON_MAX_DEPTH) {
                return QoreConstantComparison::TOO_DEEP;
            }
            const QoreHashNode* lh = l.get<const QoreHashNode>();
            const QoreHashNode* rh = r.get<const QoreHashNode>();
            if (lh->size() != rh->size()) {
                return QoreConstantComparison::OTHER;
            }
            ConstHashIterator i(lh);
            while (i.next()) {
                bool exists;
                QoreValue rv = rh->getKeyValueExistence(i.getKey(), exists);
                if (!exists) {
                    return QoreConstantComparison::OTHER;
                }
                QoreConstantComparison rc = q_compare_constant_value(i.get(), rv, depth + 1);
                if (rc != QoreConstantComparison::SAME) {
                    return rc;
                }
            }
            return QoreConstantComparison::SAME;
        }
        default:
            break;
    }
    return l.isEqualHard(r) ? QoreConstantComparison::SAME : QoreConstantComparison::OTHER;
}

bool qore_redeclaration_values_same(const QoreValue& l, const QoreValue& r) {
    // the values of an enum are scalars, so the depth limit is not reached; a value that could not be compared is not
    // the same (fail closed)
    return q_compare_constant_value(l, r) == QoreConstantComparison::SAME;
}

static thread_local unsigned qore_redeclaration_fold_depth = 0;

bool qore_parse_redeclaration_fold_active() {
    return qore_redeclaration_fold_depth > 0;
}

QoreRedeclarationFoldHelper::QoreRedeclarationFoldHelper() {
    ++qore_redeclaration_fold_depth;
}

QoreRedeclarationFoldHelper::~QoreRedeclarationFoldHelper() {
    assert(qore_redeclaration_fold_depth);
    --qore_redeclaration_fold_depth;
}

int qore_ns_private::parseCheckEnumRedeclarationTree() {
    int err = 0;
    if (!pending_enum_redecls.empty() && parseCheckEnumRedeclarations()) {
        err = -1;
    }
    for (nsmap_t::iterator i = nsl.nsmap.begin(), e = nsl.nsmap.end(); i != e; ++i) {
        if (i->second->priv->parseCheckEnumRedeclarationTree() && !err) {
            err = -1;
        }
    }
    return err;
}

int qore_ns_private::parseCheckEnumRedeclarations() {
    int err = 0;
    QoreProgram* pgm = getProgram();
    for (QoreEnumDecl* ed : pending_enum_redecls) {
        // a parse that has failed is not committed: its redeclarations are only released, and their values are not
        // evaluated, as the redeclarations of constants are not (fail closed; qore#9159)
        if (qore_program_ops(pgm).parseExceptionRaised()) {
            err = -1;
            break;
        }
        qore_enum_decl_private* redecl = qore_enum_decl_private::get(*ed);
        QoreEnumDecl* existing = enumList.find(ed->getName());
        // the enum is kept in place of the redeclaration until the parse is committed or rolled back
        assert(existing);
        if (!existing) {
            continue;
        }
        qore_enum_decl_private* existing_priv = qore_enum_decl_private::get(*existing);
        // the values of the redeclaration are resolved and evaluated as those of any enum of the parse (qore#9207),
        // and its references to the members of the enum are to its own members, as for an enum declared new; a
        // redeclaration whose initialization fails has reported its errors and is not compared
        int init_err;
        {
            NamespaceParseContextHelper nspch(this);
            init_err = redecl->parseInitRedeclaration(*existing_priv);
        }
        if (init_err || qore_program_ops(pgm).parseExceptionRaised()) {
            err = -1;
            break;
        }
        if (redecl->parseEqual(*existing_priv, true)) {
            continue;
        }
        const char* existing_module = existing_priv->getModuleName();
        // only the enum of a module is compared (q_inherited_api_redeclaration())
        assert(existing_module);
        const char* new_module = redecl->getModuleName();
        std::string by(new_module ? std::string("module \"") + new_module + "\"" : "code outside a module");
        std::string nspath;
        getPath(nspath, true);
        parse_error(*redecl->getParseLocation(), "enum \"%s\" has already been defined in namespace \"%s\" by module "
            "\"%s\"; %s cannot declare it again with another base type or other members or values", ed->getName(),
            nspath.c_str(), existing_module, by.c_str());
        err = -1;
    }
    // the redeclarations are no longer needed
    pending_enum_redecls.clear();
    return err;
}

int qore_ns_private::parseCheckConstantRedeclarationTree() {
    int err = 0;
    if (!pending_const_redecls.empty() && parseCheckConstantRedeclarations()) {
        err = -1;
    }
    for (QoreNamespace* ns : qore_namespaces_to_walk(nsl.nsmap)) {
        if (ns->priv->parseCheckConstantRedeclarationTree() && !err) {
            err = -1;
        }
    }
    return err;
}

int qore_ns_private::parseCheckConstantRedeclarations() {
    int err = 0;
    QoreProgram* pgm = getProgram();
    for (ConstantEntry* redecl : pending_const_redecls) {
        // a parse that has failed is not committed: its redeclarations are only released, as the initializers of a
        // failed parse are not prepared for a delayed evaluation and must not be evaluated (fail closed; qore#9159)
        if (qore_program_ops(pgm).parseExceptionRaised()) {
            break;
        }
        assert(redecl);
        const char* cname = redecl->getName();
        ConstantEntry* existing = constant.findEntry(cname);
        // the constant is kept in place of the redeclaration until the parse is committed or rolled back
        assert(existing);
        if (!existing) {
            continue;
        }
        // the redeclaration is initialized in this namespace, as the namespace that the parse declared it in is
        // deleted with the parse; pure builtin calls on values in it are folded, to compare its value (its parse tree
        // is dropped afterwards)
        int init_err;
        {
            NamespaceParseContextHelper nspch(this);
            QoreRedeclarationFoldHelper fold_helper;
            init_err = redecl->parseInit(ClassNs(this));
        }
        if (init_err || qore_program_ops(pgm).parseExceptionRaised()) {
            // the error has been raised; the parse is not committed
            err = -1;
            break;
        }
        ExceptionSink xsink;
        QoreValue existing_val, redecl_val;
        bool comparable = q_get_comparable_constant_value(*existing, existing_val, &xsink, true)
            && q_get_comparable_constant_value(*redecl, redecl_val, &xsink, false);
        QoreConstantComparison cmp = comparable ? q_compare_constant_value(existing_val, redecl_val)
            : QoreConstantComparison::OTHER;
        if (cmp == QoreConstantComparison::TOO_DEEP) {
            // containers nested too deeply are not compared
            comparable = false;
        }
        bool equal = comparable && cmp == QoreConstantComparison::SAME;
        existing_val.discard(&xsink);
        redecl_val.discard(&xsink);
        if (xsink) {
            qore_program_private::addParseException(pgm, xsink);
            err = -1;
        }
        if (equal) {
            continue;
        }
        std::string nspath;
        getPath(nspath, true);
        const char* existing_module = existing->getModuleName();
        // only the constant of a module is compared (q_inherited_api_redeclaration())
        assert(existing_module);
        const char* redecl_module = redecl->getModuleName();
        std::string by(redecl_module ? std::string("module \"") + redecl_module + "\"" : "code outside a module");
        parse_error(*redecl->loc, "constant \"%s\" has already been defined in namespace \"%s\" by module \"%s\"; %s "
            "cannot declare it again with %s", cname, nspath.c_str(), existing_module, by.c_str(),
            comparable ? "another value"
                : "a value that cannot be compared at parse time");
        err = -1;
    }
    // the redeclarations are no longer needed
    ExceptionSink xsink;
    pending_const_redecls.clear(&xsink);
    if (xsink) {
        qore_program_private::addParseException(getProgram(), xsink);
        err = -1;
    }
    return err;
}

int qore_ns_private::parseCheckTypedefRedeclarations() {
    int err = 0;
    for (const auto& i : pending_typedef_redecls) {
        const char* tdname = i.first.c_str();
        TypedefEntry* redecl = i.second.get();
        assert(redecl);
        typedef_map_t::iterator ti = typedefMap.find(i.first);
        // the inherited typedef is kept in place of the redeclaration until the parse is committed or rolled back
        assert(ti != typedefMap.end());
        if (ti == typedefMap.end()) {
            continue;
        }
        int terr = 0;
        const QoreTypeInfo* redecl_type = redecl->parseResolve(tdname, terr);
        if (terr) {
            // the error has been raised
            err = -1;
            continue;
        }
        const QoreTypeInfo* type = ti->second->parseResolve(tdname, terr);
        if (terr) {
            err = -1;
            continue;
        }
        // the kept typedef can be a copy of the Program's parent, whose enums are copies of the parent's (EnumList's
        // copy constructor), while the redeclaration names this Program's enum: copies of the same enum are the same
        // type here
        bool same;
        {
            QoreEnumCopyIdentityHelper enum_identity;
            same = QoreTypeInfo::equal(type, redecl_type);
        }
        if (!same) {
            std::string nspath;
            getPath(nspath, true);
            // types that have the same name, such as those of two enums of the same name in other namespaces, are
            // named with the paths of the declarations that they name, which show what differs (qore#8975)
            const char* type_name = QoreTypeInfo::getName(type);
            const char* redecl_type_name = QoreTypeInfo::getName(redecl_type);
            if (!strcmp(type_name, redecl_type_name)) {
                type_name = QoreTypeInfo::getPath(type);
                redecl_type_name = QoreTypeInfo::getPath(redecl_type);
            }
            parse_error(redecl->loc ? *redecl->loc : get_runtime_location_safe(),
                "typedef '%s' has already been defined in '%s' as '%s' and cannot be declared again as '%s'", tdname,
                nspath.c_str(), type_name, redecl_type_name);
            err = -1;
        }
    }
    // the redeclarations are no longer needed
    pending_typedef_redecls.clear();
    return err;
}

int qore_ns_private::parseInitTypedefs() {
    int err = 0;
    // every typedef is resolved, or a type that is not known could be accepted (qore#9787); the time is
    // proportional to the number of typedefs
    for (const std::string& tdname : pending_typedef_names) {
        typedef_map_t::iterator i = typedefMap.find(tdname);
        if (i == typedefMap.end()) {
            continue;
        }
        if (i->second->check_shadow) {
            i->second->check_shadow = false;
            getRootNS()->rpriv->parseCheckTypedefShadowedByQore(i->second->loc, tdname.c_str(), this);
        }
        int terr = 0;
        i->second->parseResolve(tdname.c_str(), terr);
        if (terr) {
            err = -1;
        }
    }
    // a redeclaration of an inherited typedef that the typedef is kept in place of must have its type, or the code
    // of the parse would use another type than the one that it declares (qore#8975)
    if (!pending_typedef_redecls.empty() && parseCheckTypedefRedeclarations() && !err) {
        err = -1;
    }
    if (nsl.parseInitTypedefs() && !err) {
        err = -1;
    }
    return err;
}

int qore_ns_private::parseInit() {
    printd(5, "qore_ns_private::parseInit() this: %p ns: %p\n", this, ns);

    // do 2nd stage parse initialization on classes
    int err = classList.parseInit();

    // do 2nd stage parse initialization on pending hashdecls
    if (hashDeclList.parseInit() && !err) {
        err = -1;
    }

    {
        NamespaceParseContextHelper nspch(this);

        // do 2nd stage parse initialization on user functions
        if (func_list.parseInit() && !err) {
            err = -1;
        }
    }

    // do 2nd stage parse initialization in subnamespaces
    if (nsl.parseInit() && !err) {
        err = -1;
    }
    return err;
}

void qore_ns_private::parseResolveHierarchy() {
    classList.parseResolveHierarchy();
    nsl.parseResolveHierarchy();
}

void qore_ns_private::parseResolveClassMembers() {
    classList.parseResolveClassMembers();
    nsl.parseResolveClassMembers();
}

void qore_ns_private::parseResolveAbstract() {
    classList.parseResolveAbstract();
    nsl.parseResolveAbstract();
}

void qore_ns_private::parseCommit() {
    // merge pending user functions
    func_list.parseCommit();

    // commit pending changes to committed classes
    classList.parseCommit();

    // parse commit namespaces and repeat for all subnamespaces
    nsl.parseCommit();

    // clear pending name lists - these items are now committed
    pending_var_names.clear();
    pending_func_names.clear();
    pending_class_names.clear();
    pending_const_names.clear();
    pending_hashdecl_names.clear();
    pending_enum_names.clear();
    pending_typedef_names.clear();
    pending_ns_names.clear();
    pending_class_exports.clear();
    pending_const_exports.clear();
    pending_enum_exports.clear();
    pending_typedef_exports.clear();
    // compared and released when the constants were initialized (qore#9159)
    assert(pending_const_redecls.empty());
    pending_const_redecls.clear(nullptr);
    // compared and released when the enums were initialized (qore#9159)
    assert(pending_enum_redecls.empty());
    pending_enum_redecls.clear();
    // compared and released when the typedefs were resolved (qore#8975)
    assert(pending_typedef_redecls.empty());
    pending_typedef_redecls.clear();
}

void qore_ns_private::parseCommitRuntimeInit(ExceptionSink* xsink) {
    ParseCommitRuntimeInitFlagHelper pcrih(getProgram());

    classList.parseCommitRuntimeInit(xsink);
    constant.parseCommitRuntimeInit();
    nsl.parseCommitRuntimeInit(xsink);
}

void qore_root_ns_private::parseCommitRuntimeInit(ExceptionSink* xsink) {
    if (commit_init_running) {
        commit_init_again = true;
        return;
    }
    // reset also if a C++ exception leaves this function
    struct RunningHelper {
        qore_root_ns_private& rns;

        RunningHelper(qore_root_ns_private& rns) : rns(rns) {
            rns.commit_init_running = true;
        }

        ~RunningHelper() {
            rns.commit_init_running = false;
            rns.commit_init_again = false;
        }
    } running(*this);
    do {
        commit_init_again = false;
        qore_ns_private::parseCommitRuntimeInit(xsink);
    } while (commit_init_again);
}

void QoreRollbackRemoval::releaseValues() {
    if (values_released) {
        return;
    }
    values_released = true;

    // no list is changed while it is gone through here: only the rollback adds to them, and no other rollback of the
    // Program runs until this one ends (see qore_program_private::checkPendingCodeInUse())
    for (Var* var : vars) {
        var->clearLocal(xsink);
    }
    for (cl_rec_t& rec : classes) {
        qore_class_private::get(*rec.cls)->parseRollbackValues(rec.vars, xsink);
    }
    for (QoreClass* qc : changed_classes) {
        qore_class_private::get(*qc)->vars.clear(xsink);
    }
    for (QoreNamespace* ns : namespaces) {
        qore_ns_private::get(*ns)->clearData(xsink);
    }

    // the constants after them, as code that runs above can read them
    for (ConstantEntry* ce : constants) {
        ce->deref(released);
    }
    constants.clear();
    for (cl_rec_t& rec : classes) {
        rec.clearConstants(released);
    }
    for (QoreNamespace* ns : namespaces) {
        qore_ns_private::get(*ns)->clearConstants(released);
    }
    released.releaseValues();

    // the other values that the pending code holds, before the code is deleted
    if (pgm) {
        qore_program_private::get(*pgm)->releasePendingCaseValues(xsink);
        qore_program_private::get(*pgm)->releasePendingModuleErrors(xsink);
    }
}

void QoreRollbackRemoval::deleteEntries() {
    for (Var* var : vars) {
        var->deref(xsink);
    }
    vars.clear();
    for (FunctionEntry* fe : functions) {
        fe->deref();
    }
    functions.clear();
    if (!changed_classes.empty()) {
        // other threads can find these classes
        std::optional<RuntimeNamespaceWriteLocker> wl;
        if (pgm) {
            wl.emplace(*pgm->getRootNS());
        }
        for (QoreClass* qc : changed_classes) {
            qore_class_private::parseRollback(*qc, xsink);
        }
        changed_classes.clear();
    }
    for (cl_rec_t& rec : classes) {
        // the pending variants first, then the class
        qore_class_private::parseRollback(*rec.cls, xsink);
        rec.release(xsink);
    }
    classes.clear();
    for (TypedHashDecl* hd : hashdecls) {
        typed_hash_decl_private::get(*hd)->deref();
    }
    hashdecls.clear();
    for (QoreEnumDecl* ed : enums) {
        qore_enum_decl_private* priv = qore_enum_decl_private::get(*ed);
        priv->namespaceDeleted(priv->getNamespace());
        priv->deref();
    }
    enums.clear();
    for (TypedefEntry* td : typedefs) {
        delete td;
    }
    typedefs.clear();
    if (!namespaces.empty()) {
        // other threads can read the namespace of a class under the read lock (QoreNamespaceEntry); no lock is needed
        // above: the entries are in no list
        std::optional<RuntimeNamespaceWriteLocker> wl;
        if (pgm) {
            wl.emplace(*pgm->getRootNS());
        }
        for (QoreNamespace* ns : namespaces) {
            qore_ns_private::get(*ns)->parseReset(xsink);
            delete ns;
        }
        namespaces.clear();
    }
}

void qore_ns_private::parseRollback(QoreRollbackRemoval& removed) {
    //printd(5, "qore_ns_private::parseRollback() '::%s' this: %p ns: %p\n", name.c_str(), this, ns);

    // delete pending global variable declarations
    pend_gvblist.clear();

    // the redeclarations of constants of other modules that were not compared with them (qore#9159)
    pending_const_redecls.takeAll(removed.constants);
    // the redeclarations of enums of other modules that were not compared with them (qore#9159)
    pending_enum_redecls.clear();
    // the redeclarations of inherited typedefs that were not compared with them (qore#8975)
    pending_typedef_redecls.clear();

    // only remove items tracked in pending_*_names (items committed in prior transactions are
    // preserved)

    // remove only global variables added in this pending transaction
    for (const auto& name : pending_var_names) {
        var_list.parseTake(name.c_str(), removed.vars);
    }
    pending_var_names.clear();

    // roll back pending function variants (also removes entirely new functions)
    func_list.parseRollback(removed.functions);
    pending_func_names.clear();

    // remove only classes added in this pending transaction
    for (const auto& name : pending_class_names) {
        classList.parseTake(name.c_str(), removed.classes);
    }
    pending_class_names.clear();

    // reset the parse state of the other classes
    classList.parseRollback(removed.changed_classes);

    // remove only constants added in this pending transaction
    for (const auto& name : pending_const_names) {
        constant.parseTake(name.c_str(), removed.constants);
    }
    pending_const_names.clear();

    // remove only hashdecls added in this pending transaction
    for (const auto& name : pending_hashdecl_names) {
        hashDeclList.parseTake(name.c_str(), removed.hashdecls);
    }
    pending_hashdecl_names.clear();

    // remove only enums added in this pending transaction
    for (const auto& name : pending_enum_names) {
        enumList.parseTake(name.c_str(), removed.enums);
    }
    pending_enum_names.clear();

    // the inherited declarations that the transaction declared too are no longer exported (qore#8948)
    for (const auto& name : pending_class_exports) {
        classList.setExported(name.c_str(), false);
    }
    pending_class_exports.clear();
    for (const auto& name : pending_const_exports) {
        constant.setInheritedExported(name.c_str(), false);
    }
    pending_const_exports.clear();
    for (const auto& name : pending_enum_exports) {
        if (QoreEnumDecl* ed = enumList.find(name.c_str())) {
            qore_enum_decl_private::get(*ed)->setModuleImported(true);
        }
    }
    pending_enum_exports.clear();
    for (const auto& name : pending_typedef_exports) {
        typedef_map_t::iterator i = typedefMap.find(name);
        if (i != typedefMap.end()) {
            i->second->redeclared_export = false;
        }
    }
    pending_typedef_exports.clear();

    // remove only typedefs added in this pending transaction
    for (const auto& name : pending_typedef_names) {
        typedef_map_t::iterator i = typedefMap.find(name);
        if (i != typedefMap.end()) {
            removed.typedefs.push_back(i->second);
            typedefMap.erase(i);
        }
    }
    pending_typedef_names.clear();

    // remove only namespaces added in this pending transaction
    for (const auto& name : pending_ns_names) {
        nsl.parseTake(name.c_str(), removed.namespaces);
    }
    pending_ns_names.clear();

    // recursively rollback child namespaces that existed before this transaction
    nsl.parseRollback(removed);
}

void qore_ns_private::parseReset(ExceptionSink* xsink) {
    // delete pending global variable declarations
    pend_gvblist.clear();

    // the redeclarations of constants of other modules that were not compared with them (qore#9159)
    pending_const_redecls.clear(xsink);
    // the redeclarations of enums of other modules that were not compared with them (qore#9159)
    pending_enum_redecls.clear();
    // the redeclarations of inherited typedefs that were not compared with them (qore#8975)
    pending_typedef_redecls.clear();

    // delete global variables
    var_list.reset();

    // delete user functions
    func_list.del();

    // clear all constants
    constant.deleteAll(xsink);
    classList.clearConstants(xsink);
    // clear all static class vars
    classList.deleteClassData(getProgram(), xsink);

    // delete pending constant list
    constant.reset();

    // delete classes
    classList.reset();

    // delete hashdecls
    hashDeclList.reset();

    // delete enums
    enumList.reset();

    // reset the subnamespaces
    nsl.parseReset(xsink);
}

bool qore_ns_private::addGlobalVars(qore_root_ns_private& rns) {
    bool ok = true;
    for (gvblist_t::iterator i = pend_gvblist.begin(), e = pend_gvblist.end(); i != e; ++i) {
        // resolve namespace
        const NamedScope& n = *((*i).name);

        const QoreProgramLocation* loc = (*i).var->getParseLocation();

        Var* v = var_list.parseFindVar(n.getIdentifier());
        if (v) {
            parse_error(*loc, "global variable '%s::%s' has been %s this Program object multiple times", name.c_str(),
                n.getIdentifier(), v->isRef() ? "imported into" : "declared in");
            if (ok) {
                ok = false;
            }
            continue;
        }

        v = (*i).takeVar();
        //printd(5, "qore_root_ns_private::addGlobalVars() resolved '%s::%s' ('%s') %p ns\n", name.c_str(),
        //  n.getIdentifier(), n.ostr, v);
        var_list.parseAdd(v);
        if (v->isUserPublic()) {
            markMayHaveUserExports();
        }
        // track the new variable name for rollback support
        pending_var_names.push_back(v->getName());
        rns.varmap.update(v->getName(), this, v);
    }
    pend_gvblist.clear();

    if (!nsl.addGlobalVars(rns) && ok) {
        ok = false;
    }

    return ok;
}
/*
void qore_ns_private::addGlobalVars(gvlist_t& pend_gvlist) {
    // take global variable decls
    for (unsigned i = 0; i < pend_gvblist.size(); ++i) {
        //printd(5, "qore_root_ns_private::parseAddNamespaceIntern() merging global var decl '%s::%s' into the " \
            "root list\n", ns->name.c_str(), ns->pend_gvblist[i].name->ostr);
        pend_gvlist.push_back(GVEntry(pend_gvblist[i], this));
    }
    pend_gvblist.zero();

    nsl.addGlobalVars(pend_gvlist);
}
*/

// finds the function \a name of the tree of \a ns at the lowest depth, the one declared last at the same depth
static void parse_find_pending_function(qore_ns_private& ns, const char* name, FunctionEntry*& best) {
    FunctionEntry* fe = ns.func_list.findNode(name);
    if (fe && (!best || ns.depth < best->getNamespace()->depth
            || (ns.depth == best->getNamespace()->depth && fe->getDeclSeq() > best->getDeclSeq()))) {
        best = fe;
    }
    for (nsmap_t::iterator i = ns.nsl.nsmap.begin(), e = ns.nsl.nsmap.end(); i != e; ++i) {
        parse_find_pending_function(*qore_ns_private::get(*i->second), name, best);
    }
}

// removes the entries of the pending function map that give a function of the tree of \a ns; their names are added
// to \a names
static void parse_release_pending_functions(fmap_t& pend_fmap, const qore_ns_private& ns,
        std::vector<std::string>& names) {
    for (fl_map_t::const_iterator i = ns.func_list.begin(), e = ns.func_list.end(); i != e; ++i) {
        fmap_t::iterator fi = pend_fmap.find(i->first);
        if (fi == pend_fmap.end()) {
            continue;
        }
        if (fi->second.obj == i->second) {
            names.push_back(i->first);
            pend_fmap.erase(fi);
        } else {
            // an entry of another function whose key is the name of this one
            pend_fmap.rekeyReleased(i->second);
        }
    }
    for (nsmap_t::const_iterator i = ns.nsl.nsmap.begin(), e = ns.nsl.nsmap.end(); i != e; ++i) {
        parse_release_pending_functions(pend_fmap, *qore_ns_private::get(*i->second), names);
    }
}

// removes the entries of the pending function map that give a function of the tree of \a ns; allocates no memory
static void parse_drop_pending_functions(fmap_t& pend_fmap, const qore_ns_private& ns) noexcept {
    for (fl_map_t::const_iterator i = ns.func_list.begin(), e = ns.func_list.end(); i != e; ++i) {
        fmap_t::iterator fi = pend_fmap.find(i->first);
        if (fi == pend_fmap.end()) {
            continue;
        }
        if (fi->second.obj == i->second) {
            pend_fmap.erase(fi);
        } else {
            pend_fmap.rekeyReleased(i->second);
        }
    }
    for (nsmap_t::const_iterator i = ns.nsl.nsmap.begin(), e = ns.nsl.nsmap.end(); i != e; ++i) {
        parse_drop_pending_functions(pend_fmap, *qore_ns_private::get(*i->second));
    }
}

void qore_root_ns_private::parseReleaseFunctions(const qore_ns_private& ns) noexcept {
    std::vector<std::string> names;
    try {
        parse_release_pending_functions(pend_fmap, ns, names);
    } catch (std::bad_alloc&) {
        // the entries are removed in any case; no other function is given their names
        parse_drop_pending_functions(pend_fmap, ns);
        return;
    }
    for (const std::string& name : names) {
        FunctionEntry* best = nullptr;
        parse_find_pending_function(*this, name.c_str(), best);
        if (!best) {
            continue;
        }
        // as in addPendingVariantIntern(): only if the committed map has no function of the name at a lower depth
        fmap_t::iterator i = fmap.find(best->getName());
        if (i == fmap.end() || i->second.depth() > best->getNamespace()->depth) {
            pend_fmap.update(best->getName(), best);
        }
    }
}

qore_ns_private* qore_ns_private::parseAddNamespace(QoreNamespace* nns) {
    std::unique_ptr<QoreNamespace> nnsh(nns);

    //printd(5, "qore_ns_private::parseAddNamespace() this: %p '%s::' adding '%s' pub: %d nns->pub: %d gvars: %d\n",
    //  this, name.c_str(), nns->getName(), pub, nns->priv->pub, nns->priv->pend_gvblist.size());

    if (!imported && !pub && nns->priv->pub && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(), *nns->priv->loc, QP_WARN_INVALID_OPERATION,
        "INVALID-OPERATION", "namespace '%s::%s' is declared public but the enclosing namespace '%s::' is not public",
        name.c_str(), nns->getName(), name.c_str());

    //printd(5, "qore_ns_private::parseAddNamespace() this: %p '%s' adding %p '%s' (exists %p)\n", this, getName(),
    //  ns, ns->getName(), priv->nsl.find(ns->getName()));

    // raise an exception if namespace collides with an object name
    if (classList.find(nns->getName())) {
        parse_error(*nns->priv->loc, "namespace name '%s' collides with class '%s'", nns->getName(), nns->getName());
        return nullptr;
    }

    nnsh.release();

    // see if a committed namespace with the same name already exists
    QoreNamespace* orig = nsl.find(nns->getName());
    if (orig) {
        orig->priv->parseAssimilate(nns);
        return orig->priv;
    }

    qore_ns_private* rv = nsl.parseAdd(nns, this);
    // track the new namespace for rollback support
    if (rv) {
        pending_ns_names.push_back(rv->name);
    }
    return rv;
}

// only called while parsing before addition to namespace tree, no locking needed
cnemap_t::iterator qore_ns_private::parseAddConstant(const QoreProgramLocation* loc, const char* cname,
        QoreValue value, bool cpub, const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo) {
    ValueHolder vh(value, 0);

    if (const ConstantEntry* existing = constant.findEntry(cname)) {
        // Root items bypass parseAssimilate(). Check inheritance on the item, as the root namespace
        // itself is never imported (qore#9251, qore#9648).
        if (root && cpub && existing->isPublic() && !existing->isSystem() && !constant.isUserPublic(*existing)
                && getRootNS()->rpriv->pending_root_redecls.insert(existing).second) {
            auto rule = q_inherited_api_redeclaration(existing->getModuleName(), get_module_context_name());
            if (rule == QoreInheritedRedeclaration::KEEP_IF_EQUAL) {
                // Compare after initialization just like ConstantList::assimilate().
                pending_const_redecls.reserveOne();
                pending_const_redecls.add(ConstantList::parseCreateEntry(loc, cname, vh.release(), typeInfo, cpub,
                    Public, parseTypeInfo));
            } else {
                delete parseTypeInfo;
                if (rule == QoreInheritedRedeclaration::KEEP_EXPORT) {
                    pending_const_exports.emplace_back(cname);
                    constant.setInheritedExported(cname, true);
                    markMayHaveUserExports();
                }
            }
            return constant.end();
        }
        std::string path;
        getPath(path, true);
        parse_error(*loc, "constant '%s' has already been defined in '%s'", cname, path.c_str());
        delete parseTypeInfo;
        return constant.end();
    }

    if (!imported && cpub && !pub && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
        "constant '%s::%s' is declared public but the enclosing namespace '%s::' is not public", name.c_str(), cname,
        name.c_str());

    cnemap_t::iterator rv = constant.parseAdd(loc, cname, vh.release(), typeInfo, cpub, Public, parseTypeInfo);
    // track the new constant for rollback support
    if (rv != constant.end()) {
        pending_const_names.push_back(cname);
        if (cpub) {
            markMayHaveUserExports();
        }
        // qore#6034: a constant that unqualified references cannot reach, as the Qore namespace has one of its name
        if (!imported) {
            if (RootQoreNamespace* root = getRootNS()) {
                root->rpriv->parseCheckConstantShadowedByQore(loc, cname, this);
            }
        }
    }
    return rv;
}

// only called while parsing before addition to namespace tree, no locking needed
void qore_ns_private::parseAddConstant(const QoreProgramLocation* loc, const NamedScope& nscope, QoreValue value,
        bool cpub, const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo) {
   ValueHolder vh(value, 0);

   QoreNamespace* sns = resolveNameScope(loc, nscope);
   if (!sns) {
      delete parseTypeInfo;
      return;
   }

   sns->priv->parseAddConstant(loc, nscope[nscope.size() - 1], vh.release(), cpub, typeInfo, parseTypeInfo);
}

// only called while parsing before addition to namespace tree, no locking needed
// returns TypedefEntry* on success, nullptr on error
TypedefEntry* qore_ns_private::parseAddTypedef(const QoreProgramLocation* loc, const char* tdname,
        const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub) {
    std::unique_ptr<QoreParseTypeInfo> pti_holder(parseTypeInfo);

    // Check for duplicate typedef name
    auto ti = typedefMap.find(tdname);
    if (ti != typedefMap.end()) {
        TypedefEntry* existing = ti->second;
        auto rule = root && pub && existing->pub && !existing->isUserPublic()
                && getRootNS()->rpriv->pending_root_redecls.insert(existing).second
            ? q_inherited_redeclaration(existing->getModuleName(), get_module_context_name())
            : QoreInheritedRedeclaration::DUPLICATE;
        if (rule != QoreInheritedRedeclaration::DUPLICATE) {
            // Compare the resolved types at parse initialization, as for a namespaced typedef (qore#8975).
            std::unique_ptr<TypedefEntry> entry(new TypedefEntry(loc, typeInfo, pti_holder.release(), pub));
            entry->parse_ns = this;
            pending_typedef_redecls.emplace_back(tdname, std::move(entry));
            if (rule == QoreInheritedRedeclaration::KEEP_EXPORT) {
                pending_typedef_exports.emplace_back(tdname);
                existing->redeclared_export = true;
                markMayHaveUserExports();
            }
            return nullptr;
        }
        std::string nspath;
        getPath(nspath, true);
        parse_error(*loc, "typedef '%s' has already been defined in '%s'", tdname, nspath.c_str());
        return nullptr;
    }

    // Check for conflict with class name
    if (classList.find(tdname)) {
        parse_error(*loc, "typedef '%s' conflicts with existing class in namespace '%s::'", tdname, name.c_str());
        return nullptr;
    }

    // Check for conflict with hashdecl name
    if (hashDeclList.find(tdname)) {
        parse_error(*loc, "typedef '%s' conflicts with existing hashdecl in namespace '%s::'", tdname, name.c_str());
        return nullptr;
    }

    // Check public visibility warning
    if (!imported && pub && !this->pub && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
        "typedef '%s::%s' is declared public but the enclosing namespace '%s::' is not public", name.c_str(), tdname,
        name.c_str());

    // Add the typedef
    TypedefEntry* entry = new TypedefEntry(loc, typeInfo, pti_holder.release(), pub);
    entry->parse_ns = this;
    typedefMap[tdname] = entry;
    pending_typedef_names.push_back(tdname);
    if (pub) {
        markMayHaveUserExports();
    }
    if (!imported) {
        if (RootQoreNamespace* root = getRootNS()) {
            entry->check_shadow = root->rpriv->parseShadowWarningEnabled(this);
        }
    }
    return entry;
}

const QoreTypeInfo* TypedefEntry::parseResolve(const char* name, int& err) {
    if (typeInfo) {
        return typeInfo;
    }
    if (!parseTypeInfo) {
        parse_error(loc ? *loc : get_runtime_location_safe(), "internal error: typedef '%s' has no type information",
            name);
        err = -1;
        return autoTypeInfo;
    }
    if (resolving) {
        parse_error(loc ? *loc : get_runtime_location_safe(), "typedef '%s' refers to itself", name);
        err = -1;
        return autoTypeInfo;
    }
    // a typedef can name another one, whose type is then resolved in this call
    if (parse_check_stack(loc ? loc : &get_runtime_location_safe())) {
        err = -1;
        return autoTypeInfo;
    }
    // the flag is cleared on every exit
    struct ResolvingGuard {
        bool& flag;
        ResolvingGuard(bool& flag) : flag(flag) {
            flag = true;
        }
        ~ResolvingGuard() {
            flag = false;
        }
    } resolving_guard(resolving);
    // the typedef names only what the names in its type refer to where it is declared, also when it is first used in
    // generic code: the type parameters of the generic function, closure, hashdecl or class being parsed are not
    // visible, and the type is cached for every later use (qore#7136)
    DeclarationTypeParamScopeHelper type_param_scope;
    std::optional<QoreParseClassHelper> class_scope;
    if (qore_ns_private* decl_ns = parse_ns ? parse_ns : parse_get_ns()) {
        class_scope.emplace(nullptr, decl_ns);
    }
    const QoreTypeInfo* rv;
    if (parse_ns) {
        // a name in the type refers to what it refers to in the namespace that declares the typedef
        NamespaceParseContextHelper nspch(parse_ns);
        rv = QoreParseTypeInfo::resolve(parseTypeInfo, loc, err);
    } else {
        rv = QoreParseTypeInfo::resolve(parseTypeInfo, loc, err);
    }
    // a typedef that refers to itself has been given a type by the inner resolution, which raised the error
    if (!typeInfo) {
        typeInfo = rv;
    }
    return typeInfo;
}

// only called while parsing inside unattached namespaces
// global tdmap is updated when namespace is attached via parseRebuildIndexes
void qore_ns_private::parseAddTypedef(const QoreProgramLocation* loc, const NamedScope& nscope,
        const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub) {
    std::unique_ptr<QoreParseTypeInfo> pti_holder(parseTypeInfo);

    QoreNamespace* sns = resolveNameScope(loc, nscope);
    if (!sns)
        return;

    sns->priv->parseAddTypedef(loc, nscope[nscope.size() - 1], typeInfo, pti_holder.release(), pub);
}

// only called with RootNS
void qore_root_ns_private::parseAddTypedefIntern(const QoreProgramLocation* loc, const NamedScope& nscope,
        const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub) {
    std::unique_ptr<QoreParseTypeInfo> pti_holder(parseTypeInfo);

    qore_ns_private* sns = parseResolveNamespace(loc, nscope);
    if (!sns) {
        return;
    }

    const char* tdname = nscope.getIdentifier();
    TypedefEntry* entry = sns->parseAddTypedef(loc, tdname, typeInfo, pti_holder.release(), pub);
    if (entry) {
        // add to global typedef map
        tdmap.update(tdname, sns, entry);
    }
}

const TypedefEntry* qore_ns_private::findLocalTypedef(const char* tdname) const {
    typedef_map_t::const_iterator i = typedefMap.find(tdname);
    if (i != typedefMap.end())
        return i->second;
    return nullptr;
}

// public, only called either in single-threaded initialization or
// while the program-level parse lock is held
int qore_ns_private::parseAddPendingClass(const QoreProgramLocation* loc, QoreClass* oc) {
    qore_class_private_holder och(oc);

    if (!imported && !pub && qore_class_private::isPublic(*oc) && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
        "class '%s::%s' is declared public but the enclosing namespace '%s::' is not public", name.c_str(),
        oc->getName(), name.c_str());

    //printd(5, "qore_ns_private::parseAddPendingClass() adding str: %s (%p)\n", oc->name, oc);
    // raise an exception if object name collides with a namespace
    if (nsl.find(oc->getName())) {
        parse_error(*loc, "class name '%s' collides with previously-defined namespace '%s'", oc->getName(),
            oc->getName());
        return -1;
    }

    // look for conflicting hashdecl
    if (hashDeclList.find(oc->getName())) {
        parse_error(*loc, "hashdecl '%s' already exists in namespace '%s::'", oc->getName(), name.c_str());
        return -1;
    }

    {
        if (const cl_rec_t* entry = classList.findEntry(oc->getName())) {
            QoreClass* c = entry->cls;
            if (root && entry->priv && !c->isSystem() && qore_class_private::isPublic(*c)
                    && qore_class_private::isPublic(*oc)
                    && getRootNS()->rpriv->pending_root_redecls.insert(c).second) {
                auto rule = q_inherited_api_redeclaration(c->getModuleName(), oc->getModuleName());
                if (rule == QoreInheritedRedeclaration::KEEP) {
                    return -1;
                }
                if (rule == QoreInheritedRedeclaration::KEEP_EXPORT) {
                    pending_class_exports.emplace_back(oc->getName());
                    classList.setExported(oc->getName(), true);
                    markMayHaveUserExports();
                    return -1;
                }
                // Classes from different modules cannot be compared (qore#9159).
                if (!qore_class_private::injected(*c)) {
                    const char* mod = oc->getModuleName();
                    std::string by(mod ? std::string("module \"") + mod + "\"" : "code outside a module");
                    parse_error(*loc, "class '%s' already exists in namespace '::' by module \"%s\"; "
                        "%s cannot declare it again", oc->getName(), c->getModuleName(), by.c_str());
                }
                return -1;
            }
            // see if the conflicting class in place has the injected flag set; if so, ignore the new class by
            // returning -1 without raising an exception
            if (!qore_class_private::injected(*c))
                parse_error(*loc, "class '%s' already exists in namespace '%s::'", oc->getName(), name.c_str());
            return -1;
        }
    }

    if (classList.add(oc)) {
        parse_error(*loc, "class '%s' is already defined in namespace '%s::'", oc->getName(), name.c_str());
        return -1;
    }
    och.release();
    // track the new class for rollback support
    pending_class_names.push_back(oc->getName());
    if (qore_class_private::isPublic(*oc)) {
        markMayHaveUserExports();
    }

    qore_class_private::get(*oc)->setNamespace(this);

    // qore#6034: a class that unqualified references cannot reach, as the Qore namespace has one of its name
    if (!imported) {
        if (RootQoreNamespace* root = getRootNS()) {
            root->rpriv->parseCheckClassShadowedByQore(loc, oc, this);
        }
    }

    //printd(5, "qore_ns_private::parseAddPendingClass() added class %p '%s' ns: %p '%s' parent: %p\n", oc,
    //    oc->getName(), this, name.c_str(), parent);

    return 0;
}

// public, only called when parsing unattached namespaces
int qore_ns_private::parseAddPendingClass(const QoreProgramLocation* loc, const NamedScope& n, QoreClass* oc) {
   qore_class_private_holder och(oc);

   //printd(5, "qore_ns_private::parseAddPendingClass() adding ns: %s (%s, %p)\n", n.ostr, oc->getName(), oc);
   QoreNamespace* sns = resolveNameScope(loc, n);
   if (!sns)
      return -1;

   return sns->priv->parseAddPendingClass(loc, och.release());
}

// public, only called either in single-threaded initialization or
// while the program-level parse lock is held
int qore_ns_private::parseAddPendingHashDecl(const QoreProgramLocation* loc, TypedHashDecl* hashdecl) {
    TypedHashDeclHolder thd(hashdecl);

    if (!imported && !pub && typed_hash_decl_private::get(*hashdecl)->isPublic()
        && parse_check_parse_option(PO_IN_MODULE))
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            "hashdecl '%s::%s' is declared public but the enclosing namespace '%s::' is not public", name.c_str(),
            hashdecl->getName(), name.c_str());

    typed_hash_decl_private::get(*hashdecl)->setNamespace(this);
    if (hashDeclList.add(hashdecl)) {
        parse_error(*loc, "hashdecl '%s' is already defined in namespace '%s::'", hashdecl->getName(), name.c_str());
        return -1;
    }

    thd.release();
    // track the new hashdecl for rollback support
    pending_hashdecl_names.push_back(hashdecl->getName());
    if (typed_hash_decl_private::get(*hashdecl)->isPublic()) {
        markMayHaveUserExports();
    }

    // qore#6034: a hashdecl that unqualified references cannot reach, as the Qore namespace has one of its name
    if (!imported) {
        if (RootQoreNamespace* root = getRootNS()) {
            root->rpriv->parseCheckHashDeclShadowedByQore(loc, hashdecl, this);
        }
    }

    return 0;
}

// public, only called when parsing unattached namespaces
int qore_ns_private::parseAddPendingHashDecl(const QoreProgramLocation* loc, const NamedScope& n,
        TypedHashDecl* hashdecl) {
   TypedHashDeclHolder thd(hashdecl);

   //printd(5, "qore_ns_private::parseAddPendingClass() adding ns: %s (%s, %p)\n", n.ostr, oc->getName(), oc);
   QoreNamespace* sns = resolveNameScope(loc, n);
   if (!sns)
      return -1;

   return sns->priv->parseAddPendingHashDecl(loc, thd.release());
}

void qore_ns_private::addEnumMemberConstants(ConstantList& dest, const ConstantList* target,
        const qore_enum_decl_private& enum_priv) {
    const QoreProgramLocation* loc = enum_priv.getParseLocation();
    for (auto* member : enum_priv.getMembers()) {
        if (dest.inList(member->getName()) || (target && target->inList(member->getName()))) {
            continue;
        }
        cnemap_t::iterator i = dest.add(member->getName(), QoreValue::makeEnum(member), enum_priv.getTypeInfo(),
            Public, loc);
        // the members of an enum a module imported are not exported with the module either
        if (enum_priv.isModuleImported()) {
            i->second->setModuleImported();
        }
    }
}

// public, only called either in single-threaded initialization or
// while the program-level parse lock is held
int qore_ns_private::parseAddPendingEnum(const QoreProgramLocation* loc, QoreEnumDecl* enumdecl) {
    QoreEnumDeclHolder ed(enumdecl);

    const char* enum_name = enumdecl->getName();
    qore_enum_decl_private* priv = qore_enum_decl_private::get(*enumdecl);

    if (!imported && !pub && priv->isPublic()
        && parse_check_parse_option(PO_IN_MODULE)) {
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            "enum '%s::%s' is declared public but the enclosing namespace '%s::' is not public", name.c_str(),
            enum_name, name.c_str());
    }

    // An enum also creates a namespace for its members. Check the enum itself first (qore#9251).
    if (QoreEnumDecl* existing = enumList.find(enum_name)) {
        auto* ep = qore_enum_decl_private::get(*existing);
        if (root && priv->isPublic() && ep->isPublic() && !ep->isSystem() && ep->isModuleImported()
                && getRootNS()->rpriv->pending_root_redecls.insert(existing).second) {
            auto rule = q_inherited_api_redeclaration(ep->getModuleName(), priv->getModuleName());
            if (rule == QoreInheritedRedeclaration::KEEP_IF_EQUAL) {
                // Keep the parsed declaration for comparison without replacing the enum or its namespace.
                pending_enum_redecls.reserveOne();
                priv->setNamespace(this);
                pending_enum_redecls.add(ed.release());
            } else if (rule == QoreInheritedRedeclaration::KEEP_EXPORT) {
                pending_enum_exports.emplace_back(enum_name);
                ep->setModuleImported(false);
                markMayHaveUserExports();
            }
        } else {
            parse_error(*loc, "enum '%s' is already defined in namespace '%s::'", enum_name, name.c_str());
        }
        return -1;
    }
    if (nsl.find(enum_name)) {
        parse_error(*loc, "enum '%s' conflicts with existing namespace '%s' in namespace '%s::'",
            enum_name, enum_name, name.c_str());
        return -1;
    }
    if (classList.find(enum_name)) {
        parse_error(*loc, "enum '%s' conflicts with existing class '%s' in namespace '%s::'",
            enum_name, enum_name, name.c_str());
        return -1;
    }

    priv->setNamespace(this);
    if (enumList.add(enumdecl)) {
        parse_error(*loc, "enum '%s' is already defined in namespace '%s::'", enum_name, name.c_str());
        return -1;
    }
    // track the new enum for rollback support; its member namespace is tracked by parseAddNamespace()
    pending_enum_names.push_back(enum_name);
    if (priv->isPublic()) {
        markMayHaveUserExports();
    }

    // Create a namespace for enum member access (e.g., EnumName::MemberName)
    QoreNamespace* enum_ns = new QoreNamespace(enum_name);
    qore_ns_private* ens_priv = qore_ns_private::get(*enum_ns);
    // the namespace has the location of the enum, which the errors of a namespace that is added give
    ens_priv->loc = loc;
    if (priv->isPublic()) {
        ens_priv->setPublic();
    }

    // Add enum members as TAG_ENUM constants in the namespace with enum type info
    ens_priv->addEnumMemberConstants(*priv);

    // Add the enum namespace to this namespace
    qore_ns_private* new_ns = parseAddNamespace(enum_ns);
    if (!new_ns) {
        // This shouldn't happen since we check for conflicts above, but handle it gracefully
        parse_error(*loc, "failed to create namespace for enum '%s' in namespace '%s::'",
            enum_name, name.c_str());
        return -1;
    }

    // Index the new namespace and its constants in the root namespace
    qore_root_ns_private* rns = getRoot();
    if (rns) {
        rns->rebuildIndexes(new_ns);
    }

    ed.release();

    return 0;
}

// public, only called when parsing unattached namespaces
int qore_ns_private::parseAddPendingEnum(const QoreProgramLocation* loc, const NamedScope& n,
        QoreEnumDecl* enumdecl) {
    QoreEnumDeclHolder ed(enumdecl);

    QoreNamespace* sns = resolveNameScope(loc, n);
    if (!sns) {
        return -1;
    }

    return sns->priv->parseAddPendingEnum(loc, ed.release());
}

int qore_ns_private::parseAddMethodToClass(const QoreProgramLocation* loc, const NamedScope& mname,
        MethodVariantBase* qcmethod, bool static_flag) {
    std::unique_ptr<MethodVariantBase> v(qcmethod);
    assert(mname.size() > 1);

    // a root-anchored path ("::NS::C::m") would name a class outside of this namespace, which is not part of the
    // namespace tree yet
    if (!*mname[0]) {
        parse_error(*loc, "out-of-line method '%s()' in namespace '%s::' cannot have a class path anchored at the root "
            "namespace; give the class path relative to the namespace or define the method outside of it",
            mname.ostr, name.c_str());
        return -1;
    }

    // the class path is relative to this namespace, as with the scoped functions and constants declared in a
    // namespace: "C::m" is a method of class C of this namespace, "I::C::m" one of class C of its child namespace I
    // (issue #6340)
    QoreNamespace* fns = ns;
    unsigned i = 0;
    for (; i < (mname.size() - 2); ++i) {
        if (!(fns = fns->priv->parseFindLocalNamespace(mname[i]))) {
            break;
        }
    }
    QoreClass* oc = fns ? fns->priv->findLoadClass(mname[mname.size() - 2]) : nullptr;

    // a path that starts with the name of this namespace is also accepted, for compatibility
    if (!oc && mname.size() > 2 && name == mname[0]) {
        unsigned m = 0;
        oc = parseMatchScopedClassWithMethod(mname, m);
    }

    if (!oc) {
        if (!fns) {
            parse_error(*loc, "cannot find namespace '%s::' in '%s()' as a child of namespace '%s::'", mname[i],
                mname.ostr, name.c_str());
        } else {
            std::string cpath(mname.ostr, strlen(mname.ostr) - strlen(mname.getIdentifier()) - 2);
            parse_error(*loc, "cannot find class '%s' for method '%s()' in namespace '%s::'", cpath.c_str(),
                mname.ostr, name.c_str());
        }
        return -1;
    }

    qore_class_private::addUserMethod(*oc, mname.getIdentifier(), v.release(), static_flag);
    return 0;
}

void qore_ns_private::scanMergeCommittedNamespace(const qore_ns_private& mns, QoreModuleContext& qmc) const {
    //printd(5, "qore_ns_private::scanMergeCommittedNamespace() this: %p '%s' mns: %p '%s'\n", this, name.c_str(),
    //  &mns, mns.name.c_str());

    // check user constants
    // NOTE: skip constant validation for imported non-builtin namespaces (e.g. child Program copies);
    // builtin namespace shells extended by user modules only have isUserPublic() true for the module's own
    // constants (imported constants are marked mod_imported), so validate them here (qore#8708)
    if (!mns.imported || mns.builtin) {
        ConstConstantListIterator cli(mns.constant);
        while (cli.next()) {
            if (!cli.isUserPublic()) {
                continue;
            }
            const ConstantEntry* existing = constant.findEntry(cli.getName().c_str());
            if (existing) {
                // Identity check: same bits means same refSelf'd node (same module re-imported
                // via different dependency paths, e.g. QUnit -> Util and FsUtil -> Util)
                if (!existing->val.isEqualValue(cli.getValue())) {
                    // For AOT binary modules, constant values may differ from the source module's
                    // values (e.g., pre-init vs post-init values) even though they originate from
                    // the same module. If both constants share the same from_module origin, treat
                    // as a benign duplicate from an already-merged dependency.
                    const char* existing_mod = existing->getModuleName();
                    const char* new_mod = cli.getEntry()->getModuleName();
                    if (!existing_mod || !new_mod || strcmp(existing_mod, new_mod) != 0) {
                        qmc.error("duplicate constant %s::%s", name.c_str(), cli.getName().c_str());
                    }
                }
            }
        }
    }

    // check user classes
    {
        ConstClassListIterator cli(mns.classList);
        while (cli.next()) {
            if (!cli.isUserPublic() || !mns.isExportedClass(*cli.get())) {
                continue;
            }

            const QoreClass* c = classList.find(cli.getName());
            if (c) {
                const qore_class_private* c_priv = qore_class_private::get(*c);
                const qore_class_private* cli_priv = qore_class_private::get(*cli.get());
                // ignore if the class is injected, already imported (same pointer), or is a copy of the
                // same original class (same classID — happens when a class is imported into a module's
                // Program container and then exported as a module declaration)
                if (c_priv != cli_priv && !qore_class_private::injected(*c)
                    && c_priv->classID != cli_priv->classID) {
                    qmc.error("duplicate class %s::%s", name.c_str(), cli.getName());
                }
            } else if (hashDeclList.find(cli.getName()))
                qmc.error("duplicate hashdecl %s::%s", name.c_str(), cli.getName());
        }
    }

    // check user functions
    for (fl_map_t::const_iterator i = mns.func_list.begin(), e = mns.func_list.end(); i != e; ++i) {
        if (!i->second->isUserPublic()) {
            continue;
        }

        FunctionEntry* fe = func_list.findNode(i->first);
        if (fe && !fe->getFunction()->injected()) {
            // Same-origin identity check (mirrors the class / constant / hashdecl checks):
            // if both sides resolve to the same QoreFunction pointer, they originate from
            // the same module reached via two different import paths (e.g. the caller
            // already has module M loaded, then loads module X which `%requires(reexport) M`
            // — M's functions appear in X's mod_pgm by reference as well as in the caller,
            // and a self-load re-traverses both). Treat as benign.
            if (i->second->getFunction() == fe->getFunction()) {
                continue;
            }
            // Fallback: match by module-of-origin name when the pointers differ but both
            // functions originate from the same module (parallel to ConstantEntry's
            // same-module benign-duplicate handling above).
            const char* src_mod = i->second->getFunction()->getModuleName();
            const char* dst_mod = fe->getFunction()->getModuleName();
            if (src_mod && dst_mod && !strcmp(src_mod, dst_mod)) {
                continue;
            }
            qmc.error("duplicate function %s::%s()", name.c_str(), i->first);
        }
        //printd(5, "qore_ns_private::scanMergeCommittedNamespace() this: %p '%s::' looking for function '%s' (%d)\n",
        //    this, name.c_str(), i->first, func_list.findNode(i->first));
    }

    // check user variables
    // NOTE: importing builtin global variables is not supported
    for (map_var_t::const_iterator i = mns.var_list.vmap.begin(), e = mns.var_list.vmap.end(); i != e; ++i) {
        if (!i->second->isUserPublic()) {
            continue;
        }
        if (var_list.vmap.find(i->first) != var_list.vmap.end()) {
            qmc.error("duplicate global variable %s::%s", name.c_str(), i->first);
        }
    }

    // check hashdecls
    {
        ConstHashDeclListIterator i(mns.hashDeclList);
        while (i.next()) {
            if (!i.isUserPublic()) {
                continue;
            }
            const TypedHashDecl* th = i.get();

            const TypedHashDecl* curr = hashDeclList.find(th->getName());
            if (curr) {
                // ignore if it's a copy of the same original hashdecl (same orig pointer —
                // happens when a hashdecl is imported into a module's Program container and
                // then exported as a module declaration)
                if (typed_hash_decl_private::get(*curr)->getOrig()
                    != typed_hash_decl_private::get(*th)->getOrig()) {
                    qmc.error("duplicate hashdecl %s::%s", name.c_str(), i.getName());
                }
            }
        }
    }

    // check enums
    // NOTE: Unlike classes, enums don't support injection, so we simply skip
    // the duplicate check if an enum with the same name already exists.
    // mergeUserPublic() will skip adding it anyway, so this is safe.
    // This allows modules to be loaded in sub-Programs without errors.
    {
        ConstEnumListIterator i(mns.enumList);
        while (i.next()) {
            if (!i.isUserPublic()) {
                continue;
            }
            // Only report error if there's a conflict with a different type
            // (e.g., a class with the same name)
            if (classList.find(i.getName())) {
                qmc.error("enum '%s' conflicts with class '%s::%s'", i.getName(), name.c_str(), i.getName());
            } else if (hashDeclList.find(i.getName())) {
                qmc.error("enum '%s' conflicts with hashdecl '%s::%s'", i.getName(), name.c_str(), i.getName());
            }
            // If an enum with the same name exists, it's fine - skip silently
        }
    }

    bool in_mod = parse_check_parse_option(PO_IN_MODULE);

    // check subnamespaces
    for (nsmap_t::const_iterator i = mns.nsl.nsmap.begin(), e = mns.nsl.nsmap.end(); i != e; ++i) {
        if (!qore_ns_private::isExportedNamespace(*i->second))
            continue;
        // see if a subnamespace with the same name exists
        const QoreNamespace* cns = nsl.find(i->first);

        //printd(5, "qore_ns_private::scanMergeCommittedNamespace() this: %p '%s::' checking %p '%s::' (pub: %d) "
        //    "cns: %p (pub: %d)\n", this, name.c_str(), i->second, i->second->getName(), i->second->priv->pub, cns,
        //    cns ? cns->priv->pub : false);
        if (!i->second->priv->pub) {
            if (in_mod && cns && cns->priv->pub)
                qmc.error("cannot merge existing public namespace '%s' with new private namespace of the same name; "
                    "namespace '%s::%s' is declared both with and without the 'public' keyword", cns->getName(),
                    name.c_str(), i->first.c_str());

            continue;
        }

        // see if a class with the same name is present
        if (classList.find(i->first.c_str())) {
            qmc.error("namespace '%s::%s' clashes with an existing class of the same name", name.c_str(),
                i->first.c_str());
            continue;
        }
        if (cns) {
            cns->priv->scanMergeCommittedNamespace(*(i->second->priv), qmc);
            continue;
        }
    }
}

bool qore_ns_private::isExportedClass(const QoreClass& qc) const {
    // the root namespace exports the classes injected into it, as before qore#8708: only the builtin namespaces
    // below it did not export anything then
    return root || !builtin || !qore_class_private::injected(qc);
}

bool qore_ns_private::hasUserExports() const {
    // a large namespace can hold many imported declarations and nothing exportable; when the check is cancelled,
    // the namespace is reported as exporting something, and the merge, which is always made whole, finds what it exports
    size_t count = 0;
    auto cancelled = [&count]() -> bool {
        return ++count > 1 && !(count % 100) && qore_check_cancel(nullptr, "namespace export scan");
    };
    {
        ConstConstantListIterator i(constant);
        while (i.next()) {
            if (i.isUserPublic() || cancelled()) {
                return true;
            }
        }
    }
    {
        ConstClassListIterator i(classList);
        while (i.next()) {
            if ((i.isUserPublic() && isExportedClass(*i.get())) || cancelled()) {
                return true;
            }
        }
    }
    {
        ConstHashDeclListIterator i(hashDeclList);
        while (i.next()) {
            if (i.isUserPublic() || cancelled()) {
                return true;
            }
        }
    }
    {
        ConstEnumListIterator i(enumList);
        while (i.next()) {
            if (i.isUserPublic() || cancelled()) {
                return true;
            }
        }
    }
    for (const auto& i : func_list) {
        if (i.second->isUserPublic() || cancelled()) {
            return true;
        }
    }
    for (const auto& i : var_list.vmap) {
        if (i.second->isUserPublic() || cancelled()) {
            return true;
        }
    }
    for (const auto& i : typedefMap) {
        if (i.second->isUserPublic() || cancelled()) {
            return true;
        }
    }
    for (const auto& i : nsl.nsmap) {
        if (isExportedNamespace(*i.second) || cancelled()) {
            return true;
        }
    }
    return false;
}

//! Returns the name of the module whose namespace is merged, for the declarations that do not record it
/** A module compiled with qcc does not record its name in its variables; nullptr if unknown
*/
static const char* get_merged_module_name(const qore_ns_private& mns) {
    const char* rv = get_module_context_name();
    if (rv) {
        return rv;
    }
    const std::vector<std::string>& mods = mns.getModuleNames();
    return mods.size() == 1 ? mods[0].c_str() : nullptr;
}

//! Returns the name of the module that declares a public variable of a module namespace, or nullptr if unknown
static const char* get_module_var_module_name(const Var& v, const qore_ns_private& mns) {
    const char* rv = v.getModuleName();
    return rv ? rv : get_merged_module_name(mns);
}

//! Records the static variables of the classes of a trusted module's Program as the module's (qore#5664)
/** A class that a module exports is the same class in every Program that imports it, with the same static
    variables, which restricted code may then read but not change; see QoreVarInfo::checkTrustedModuleWrite()
*/
static void mark_trusted_module_statics(const qore_root_ns_private& mod_root) {
    assert(mod_root.pgm);
    qore_program_id_t pgm_id = mod_root.pgm->getProgramId();
    QorePrivateNamespaceIterator qpni(const_cast<qore_root_ns_private*>(&mod_root));
    while (qpni.next()) {
        const qore_ns_private* ns = qpni.get();
        ConstClassListIterator cli(ns->classList);
        while (cli.next()) {
            qore_class_private* qc = qore_class_private::get(*const_cast<QoreClass*>(cli.get()));
            // only the classes that the module declares in Qore: not the system classes, which every Program has,
            // nor the classes of other modules that the module imported (their own module records them), nor the
            // classes of binary modules, which hold their static state in C++ and decide themselves who may change
            // it (an accessor-backed static calls the module's code for every read and write)
            if (qc->vars.empty() || qc->sys || qc->spgm.load(std::memory_order_acquire) != mod_root.pgm) {
                continue;
            }
            const char* module_name = qc->getModuleName();
            if (!module_name) {
                module_name = get_merged_module_name(*ns);
            }
            // the class path without the root namespace's "::" prefix
            std::string class_path = qc->path.compare(0, 2, "::") ? qc->path : qc->path.substr(2);
            for (auto& v : qc->vars.member_list) {
                if (v.second) {
                    v.second->setTrustedModule(pgm_id, module_name, class_path, v.first);
                }
            }
        }
    }
}

void qore_root_ns_private::copyMergeCommittedModuleNamespace(const qore_root_ns_private& mns) {
    // the public variables of a trusted module are shared by all its importers, which may not change them when they
    // are restricted (qore#5664); a module whose Program has a sandbox manager is a tenant's own module
    QoreProgram* module_var_importer = pgm && mns.pgm && qore_program_private::isTrustedModuleProgram(*mns.pgm)
        ? pgm : nullptr;
    if (module_var_importer) {
        // and so are the static variables of its classes
        mark_trusted_module_statics(mns);
    }
    qore_ns_private::copyMergeCommittedNamespace(mns, module_var_importer);
}

void qore_ns_private::markCopiedModuleVarImports(QoreProgram* importer, bool src_trusted_module) {
    for (auto& i : var_list.vmap) {
        Var* v = i.second;
        if (!v->isRef() || v->isTrustedModuleVarImport()) {
            continue;
        }
        const Var* target = v->getRefTarget();
        if (target->isTrustedModuleVarImport()) {
            // the same module variable that the source Program imported
            v->setTrustedModuleVarImport(importer, *target, path);
        } else if (src_trusted_module && !target->isRef() && target->isPublic()) {
            // a public variable of the trusted module whose Program created the new Program
            v->setTrustedModuleVarImport(importer, get_module_var_module_name(*target, *this), path);
        }
    }
}

void qore_root_ns_private::markCopiedModuleVarImportsFrom(const qore_root_ns_private& src) {
    assert(pgm);
    const QoreProgram* src_pgm = src.pgm;
    bool src_trusted_module = src_pgm && qore_program_private::isTrustedModuleProgram(*src_pgm);
    if (src_trusted_module) {
        // the new Program shares the classes of the trusted module that created it, with their static variables
        mark_trusted_module_statics(src);
    }
    QorePrivateNamespaceIterator qpni(this);
    while (qpni.next()) {
        qpni.get()->markCopiedModuleVarImports(pgm, src_trusted_module);
    }
}

//! Merges the exported declarations of a module's namespace into a namespace of an importing Program (qore#9292)
/** The merge is all or nothing.  prepare() makes everything that the merge adds, outside the namespaces of the importing
    Program: copies of the declarations, new namespaces, and the entries of the indexes of the root namespace; it also
    makes room in the containers that need it.  An allocation failure is thrown there, and this object then releases
    what it made; the namespaces have at most containers with more capacity.  commit() moves what was made to the
    namespaces and to the indexes and cannot fail: vectors and hash maps have room, and the entries of the other maps
    are moved with their nodes.  Only the lookup index of a large list of constants can allocate there, and the list is
    searched without it if it cannot (see cnemap_t).

    The namespaces of the importing Program are not changed before commit(), so a name must be looked up both in the
    namespace and in what is to be added to it (Addition).  The caller holds the write lock of the runtime namespace of
    the importing Program and the read lock of the module's (RuntimeNamespaceMergeLocker), so no other thread reads the
    namespaces in between.
*/
class QoreNamespaceMerge {
public:
    //! @param target the namespace of the importing Program
    DLLLOCAL explicit QoreNamespaceMerge(qore_ns_private& target) : target(target), root(target.getRoot()) {
    }

    DLLLOCAL ~QoreNamespaceMerge() {
        // the additions to a new namespace are released before the namespace, which an earlier addition holds
        while (!additions.empty()) {
            additions.pop_back();
        }
    }

    QoreNamespaceMerge(const QoreNamespaceMerge&) = delete;
    QoreNamespaceMerge& operator=(const QoreNamespaceMerge&) = delete;

    //! Makes everything that the merge adds; can throw std::bad_alloc
    DLLLOCAL void prepare(const qore_ns_private& mns, QoreProgram* module_var_importer);

    //! Adds what prepare() made
    DLLLOCAL void commit() noexcept;

private:
    //! What the merge adds to one namespace
    struct Addition {
        qore_ns_private& ns;
        //! the sink of the release of the classes, made before them (qore#7841)
        ExceptionSink& xsink;
        ConstantList constants;
        QoreClassList classes;
        HashDeclList hashdecls;
        //! the parents that hashdecls of the namespace get with the hashdecls added
        std::vector<HashDeclParentUpdate> hashdecl_parents;
        FunctionList functions;
        GlobalVariableList vars;
        EnumList enums;
        typedef_map_t typedefs;
        std::vector<std::string> module_names;
        //! the new subnamespaces, owned by this object until they are added
        nsmap_t namespaces;
        //! the new subnamespaces in the order in which they are added
        std::vector<QoreNamespace*> namespace_order;

        DLLLOCAL Addition(qore_ns_private& ns, ExceptionSink& xsink) : ns(ns), xsink(xsink), constants(&ns) {
        }

        DLLLOCAL ~Addition() {
            // a hashdecl or an enum that is still referenced does not keep a pointer to the namespace
            hashdecls.namespaceDeleted(&ns);
            enums.namespaceDeleted(&ns);
            classes.releaseMerged(xsink);
            for (auto& i : typedefs) {
                delete i.second;
            }
            for (auto& i : namespaces) {
                delete i.second;
            }
        }

        Addition(const Addition&) = delete;
        Addition& operator=(const Addition&) = delete;

        //! returns the subnamespace with the given name that the namespace has or that is added to it, or nullptr
        DLLLOCAL QoreNamespace* findNamespace(const std::string& name) const {
            nsmap_t::const_iterator i = ns.nsl.nsmap.find(name);
            if (i != ns.nsl.nsmap.end()) {
                return i->second;
            }
            i = namespaces.find(name);
            return i == namespaces.end() ? nullptr : i->second;
        }

        //! returns the enum with the given name that the namespace has or that is added to it, or nullptr
        DLLLOCAL QoreEnumDecl* findEnum(const char* name) {
            QoreEnumDecl* ed = ns.enumList.find(name);
            return ed ? ed : enums.find(name);
        }

        //! returns true if the namespace has a type with the given name or if one is added to it
        DLLLOCAL bool hasType(const std::string& name) {
            const char* n = name.c_str();
            return ns.typedefMap.find(name) != ns.typedefMap.end() || typedefs.find(name) != typedefs.end()
                || ns.classList.find(n) || classes.find(n)
                || ns.hashDeclList.find(n) || hashdecls.find(n)
                || findEnum(n);
        }

        //! makes the new namespace a subnamespace of the namespace, to which commit() adds it
        DLLLOCAL void addNamespace(std::unique_ptr<QoreNamespace>&& nns);

        DLLLOCAL void prepareTypedefs(const qore_ns_private& mns);
        DLLLOCAL void prepareModuleNames(const qore_ns_private& mns);
        DLLLOCAL void reserve();
        DLLLOCAL void commit() noexcept;
    };

    //! returns what the merge adds to the given namespace
    DLLLOCAL Addition& getAddition(qore_ns_private& ns);

    DLLLOCAL void prepareNamespace(qore_ns_private& ns, const qore_ns_private& mns, QoreProgram* module_var_importer);
    DLLLOCAL void prepareEnumNamespaces(Addition& a, const qore_ns_private& mns);
    DLLLOCAL void prepareIndexes();

    qore_ns_private& target;
    //! the root namespace of the importing Program, or nullptr if the namespace is not attached to one
    qore_root_ns_private* root;
    //! made before the declarations and destroyed after them
    ExceptionSink xsink;
    //! an addition to a namespace comes before the additions to its new subnamespaces
    std::vector<std::unique_ptr<Addition>> additions;
    //! the additions by namespace
    std::unordered_map<const qore_ns_private*, Addition*> addition_map;

    //! the entries for the indexes of the root namespace
    fmap_t fmap;
    varmap_t varmap;
    cnmap_t cnmap;
    clmap_t clmap;
    thdmap_t thdmap;
    edmap_t edmap;
    tdmap_t tdmap;
    NamespaceMap nsmap;
    NamespaceDepthList nshlist;
};

void QoreNamespaceMerge::Addition::addNamespace(std::unique_ptr<QoreNamespace>&& nns) {
    qore_ns_private* priv = qore_ns_private::get(*nns);
    // the namespace has its place in the tree before it can be found there, as its depth and its path, and the root
    // namespace found through it, are used to prepare what is added to it
    priv->imported = true;
    priv->parent = &ns;
    priv->updateDepthRecursive(ns.depth + 1);
    QORE_CLASS_COPY_FAULT_POINT();
    priv->updatePathRecursive();
    QORE_CLASS_COPY_FAULT_POINT();
    q_reserve_one(namespace_order);
    QORE_CLASS_COPY_FAULT_POINT();
    namespaces.emplace(priv->name, nns.get());
    namespace_order.push_back(nns.release());
}

void QoreNamespaceMerge::Addition::prepareTypedefs(const qore_ns_private& mns) {
    for (const auto& i : mns.typedefMap) {
        // a typedef that conflicts with an existing type is skipped
        if (!i.second->isUserPublic() || hasType(i.first)) {
            continue;
        }
        QORE_CLASS_COPY_FAULT_POINT();
        std::unique_ptr<TypedefEntry> td(new TypedefEntry(*i.second));
        // the importing Program uses the typedef but does not export it in turn
        td->mod_imported = true;
        QORE_CLASS_COPY_FAULT_POINT();
        typedefs.emplace(i.first, td.get());
        td.release();
    }
}

void QoreNamespaceMerge::Addition::prepareModuleNames(const qore_ns_private& mns) {
    // Merge the source namespace's contributing modules into the destination so
    // module-name lookups (isFromModule / get_module_root_ns_intern) see every
    // module that contributed to the merged namespace.  This replaces the old
    // single-string "fix-up" heuristics that picked one canonical contributor
    // by namespace-name == module-name matching — that picked the wrong module
    // whenever (a) the namespace name didn't match its first contributor's
    // module name (e.g. HttpServerUtil publishing into ::HttpServer), and
    // (b) a different loaded module happened to share the namespace's name
    // (e.g. the qorus HttpServer module).
    for (const auto& m : mns.from_modules) {
        if (std::find(ns.from_modules.begin(), ns.from_modules.end(), m) == ns.from_modules.end()
            && std::find(module_names.begin(), module_names.end(), m) == module_names.end()) {
            QORE_CLASS_COPY_FAULT_POINT();
            module_names.push_back(m);
        }
    }
}

void QoreNamespaceMerge::Addition::reserve() {
    ns.constant.reserveMerged(constants);
    ns.hashDeclList.reserveMerged(hashdecls);
    ns.func_list.reserveMerged(functions);
    ns.var_list.reserveMerged(vars);
    ns.enumList.reserveMerged(enums);
    q_reserve_nodes(ns.nsl.nsmap, namespaces.size());
    if (!module_names.empty()) {
        QORE_CLASS_COPY_FAULT_POINT();
        q_reserve_more(ns.from_modules, module_names.size());
    }
}

void QoreNamespaceMerge::Addition::commit() noexcept {
    ns.constant.takeMerged(constants);
    ns.classList.takeMerged(classes);
    ns.hashDeclList.takeMerged(hashdecls);
    for (auto& i : hashdecl_parents) {
        i.apply();
    }
    ns.func_list.takeMerged(functions);
    ns.var_list.takeMerged(vars);
    ns.enumList.takeMerged(enums);
    q_take_nodes(ns.typedefMap, typedefs);
    for (std::string& m : module_names) {
        ns.from_modules.push_back(std::move(m));
    }
    module_names.clear();
#ifdef DEBUG
    const size_t buckets = q_bucket_count(ns.nsl.nsmap, 0);
#endif
    for (QoreNamespace* nns : namespace_order) {
        const qore_ns_private* priv = qore_ns_private::get(*nns);
        assert(priv->parent == &ns);
        ns.nsl.nsmap.insert(namespaces.extract(priv->name));
        if ((!priv->builtin && !priv->imported) || priv->may_have_user_exports) {
            ns.markMayHaveUserExports();
        }
    }
    assert(namespaces.empty());
#ifdef DEBUG
    assert(q_bucket_count(ns.nsl.nsmap, 0) == buckets);
#endif
}

QoreNamespaceMerge::Addition& QoreNamespaceMerge::getAddition(qore_ns_private& ns) {
    auto i = addition_map.find(&ns);
    if (i != addition_map.end()) {
        return *i->second;
    }
    QORE_CLASS_COPY_FAULT_POINT();
    q_reserve_one(additions);
    QORE_CLASS_COPY_FAULT_POINT();
    std::unique_ptr<Addition> a(new Addition(ns, xsink));
    QORE_CLASS_COPY_FAULT_POINT();
    addition_map.emplace(&ns, a.get());
    additions.push_back(std::move(a));
    return *additions.back();
}

void QoreNamespaceMerge::prepareEnumNamespaces(Addition& a, const qore_ns_private& mns) {
    // Create namespaces for enum member access (e.g., EnumName::MemberName)
    // This must be done after merging enums since mergeUserPublic only copies the enum declaration
    ConstEnumListIterator i(mns.enumList);
    while (i.next()) {
        if (!i.isUserPublic()) {
            continue;
        }
        const char* enum_name = i.getName();
        const QoreEnumDecl* local_ed = a.findEnum(enum_name);
        if (!local_ed) {
            continue;
        }
        const qore_enum_decl_private* ed_priv = qore_enum_decl_private::get(*local_ed);
        // The enum-member namespace and its member constants are (re)created here while
        // merging a module into this program. Both the QoreNamespace(const char*) ctor and
        // ConstantList::add() attribute new items to the *current* module-load context
        // (get_module_context_name()) — i.e. the module being merged, not the module that
        // declares the enum. When an importing module's self-contained AOT program is merged
        // in, a dependency's enum (e.g. SqlUtil's "PartitionVerifiedBy") would thus be
        // falsely tagged as belonging to the importer, and that false attribution accumulates
        // across every importer. It misdirects module-root resolution that relies on
        // QoreNamespace::isFromModule() and on the member constants' module attribution
        // (namespaceHasDirectItemFromModule) — notably the Python qoreloader's
        // getModuleRootNs(), which then roots `qore.<Module>` at the dependency's enum
        // namespace and hides the module's real classes. Scope the module context to the
        // enum's declaring module so the namespace and its member constants are attributed
        // correctly.
        QoreModuleNameContextHelper enum_ctx(ed_priv->getModuleName());
        // Check if namespace for this enum already exists
        QoreNamespace* enum_ns = a.findNamespace(enum_name);
        if (!enum_ns) {
            // Create new namespace for enum members
            QORE_CLASS_COPY_FAULT_POINT();
            std::unique_ptr<QoreNamespace> nns(new QoreNamespace(enum_name));
            qore_ns_private::get(*nns)->setPublic();
            enum_ns = nns.get();
            a.addNamespace(std::move(nns));
        }
        // Add enum members as TAG_ENUM constants in the namespace
        qore_ns_private& ens_priv = *qore_ns_private::get(*enum_ns);
        qore_ns_private::addEnumMemberConstants(getAddition(ens_priv).constants, &ens_priv.constant, *ed_priv);
    }
}

void QoreNamespaceMerge::prepareNamespace(qore_ns_private& ns, const qore_ns_private& mns,
        QoreProgram* module_var_importer) {
    printd(5, "QoreNamespaceMerge::prepareNamespace() ns: %p '%s'\n", &ns, ns.name.c_str());

    Addition& a = getAddition(ns);

    a.constants.mergeUserPublic(mns.constant, ns.constant);
    a.classes.mergeUserPublic(mns.classList, &mns, ns.classList, xsink);
    a.hashdecls.mergeUserPublic(mns.hashDeclList, &ns, ns.hashDeclList, a.hashdecl_parents);
    a.functions.mergeUserPublic(mns.func_list, &ns, ns.func_list);
    // a trusted module's public variables are read-only in the importer when it is restricted (qore#5664)
    a.vars.mergePublic(mns.var_list, module_var_importer,
        module_var_importer ? get_merged_module_name(mns) : nullptr, ns.path);
    a.enums.mergeUserPublic(mns.enumList, &ns, ns.enumList);
    a.prepareTypedefs(mns);
    prepareEnumNamespaces(a, mns);

    // add sub namespaces
    for (const auto& i : mns.nsl.nsmap) {
        if (!qore_ns_private::isExportedNamespace(*i.second)) {
            continue;
        }

        const qore_ns_private& mpriv = *qore_ns_private::get(*i.second);
        QoreNamespace* nns = a.findNamespace(i.first);
        if (!nns) {
            QORE_CLASS_COPY_FAULT_POINT();
            std::unique_ptr<QoreNamespace> holder((new qore_ns_private(i.first.c_str(), mpriv))->ns);
            nns = holder.get();
            a.addNamespace(std::move(holder));
        }

        qore_ns_private& npriv = *qore_ns_private::get(*nns);
        getAddition(npriv).prepareModuleNames(mpriv);
        prepareNamespace(npriv, mpriv, module_var_importer);
    }
}

void QoreNamespaceMerge::prepareIndexes() {
    // Namespace merges only add committed objects, so existing root-map entries remain valid, and the namespaces' names
    // and depths are unchanged: only what is added is indexed, in the order of the merge.
    for (auto& i : additions) {
        Addition& a = *i;
        qore_root_ns_private::rebuildFunctionIndexes(fmap, a.functions, &a.ns);
        qore_root_ns_private::rebuildVariableIndexes(varmap, a.vars, &a.ns);
        qore_root_ns_private::rebuildConstantIndexes(cnmap, a.constants, &a.ns);
        qore_root_ns_private::rebuildClassIndexes(clmap, a.classes, &a.ns);
        qore_root_ns_private::rebuildHashDeclIndexes(thdmap, a.hashdecls, &a.ns);
        qore_root_ns_private::rebuildEnumIndexes(edmap, a.enums, &a.ns);
        qore_root_ns_private::rebuildTypedefIndexes(tdmap, a.typedefs, &a.ns);
        for (QoreNamespace* nns : a.namespace_order) {
            QORE_CLASS_COPY_FAULT_POINT();
            nsmap.update(qore_ns_private::get(*nns));
            QORE_CLASS_COPY_FAULT_POINT();
            nshlist.add(qore_ns_private::get(*nns));
        }
    }
    root->nsmap.reserveMerged(nsmap);
    root->nshlist.reserveMerged(nshlist);
}

void QoreNamespaceMerge::prepare(const qore_ns_private& mns, QoreProgram* module_var_importer) {
    prepareNamespace(target, mns, module_var_importer);
    for (auto& i : additions) {
        i->reserve();
    }
    if (root) {
        prepareIndexes();
    }
}

void QoreNamespaceMerge::commit() noexcept {
#ifdef DEBUG
    assert_runtime_namespace_write(&target);
#endif
    for (auto& i : additions) {
        i->commit();
    }
    if (root) {
        root->fmap.takeMerged(fmap);
        root->varmap.takeMerged(varmap);
        root->cnmap.takeMerged(cnmap);
        root->clmap.takeMerged(clmap);
        root->thdmap.takeMerged(thdmap);
        root->edmap.takeMerged(edmap);
        root->tdmap.takeMerged(tdmap);
        root->nsmap.takeMerged(nsmap);
        root->nshlist.takeMerged(nshlist);
    }
}

void qore_ns_private::copyMergeCommittedNamespace(const qore_ns_private& mns, QoreProgram* module_var_importer) {
    // the sink of the merge
    QORE_CLASS_COPY_FAULT_POINT();
    QoreNamespaceMerge merge(*this);
    merge.prepare(mns, module_var_importer);
    merge.commit();
}

void qore_ns_private::parseAssimilate(QoreNamespace* ans) {
    //printd(5, "qore_ns_private::parseAssimilate() this: %p (%p) '%s' pub: %d imported: %d ans->pub: %d ans->imported: %d (%p)\n", this, ns, name.c_str(), pub, imported, ans->priv->pub, ans->priv->imported, ans);
    // delete source namespace on exit
    std::unique_ptr<QoreNamespace> ns_ptr(ans);

    qore_ns_private* pns = ans->priv;

    // Track the current module as a contributor when this namespace is being extended
    // from inside a module's parse, but only when the module is the namespace's
    // canonical declarer (the namespace name matches the module name).  Adding the
    // module unconditionally — even for empty intermediate namespaces routed
    // through (e.g. `OMQ` and `OMQ::UserApi` levels in a module that only declares
    // `OMQ::UserApi::Mapper::Foo`) — falsely tags host-provided namespaces (e.g.
    // qorus-core's native `OMQ::UserApi` in the universal Java compile context)
    // as module-owned and trips the JNI legacy `qore.<X>` rejection.  The set-based
    // contributor tracking remains useful for cases where a module declares a
    // namespace whose name matches its own module name — those still get added
    // here — and for cases where two different modules each declare the same
    // public namespace (e.g. ::HttpServer fed by HttpServerUtil and qorus's own
    // HttpServer module): both sides set the canonical match here at parse time
    // and the contributor list is merged via copyMergeCommittedNamespace at
    // commit/import time, which is where multi-contributor cases actually arise.
    const char* mod_name = get_module_context_name();
    if (mod_name && name == mod_name) {
        addModuleName(mod_name);
    }

    // ensure that either both namespaces are public or both are not
    if (parse_check_parse_option(PO_IN_MODULE) && (pub != pns->pub)) {
        if (!imported) {
            std::string path;
            getPath(path, true);
            parse_error(*ans->priv->loc, "namespace '%s' is declared both with and without the 'public' keyword", path.c_str());
        } else if (!pub && !builtin) {
            // issue #3504: if an existing imported user namespace is not public, and a new namespace is public, then
            // change the current namespace to public
            pub = true;
        }
    }

    // assimilate pending constants
    // assimilate target list - if there were errors then the list will be deleted anyway
    if (pns->may_have_user_exports) {
        markMayHaveUserExports();
    }
    constant.assimilate(pns->constant, "namespace", name.c_str(), &pending_const_names, &pending_const_exports);

    // assimilate classes
    classList.assimilate(pns->classList, *this, &pending_class_names, &pending_class_exports);

    // assimilate hashdecls
    hashDeclList.assimilate(pns->hashDeclList, *this, &pending_hashdecl_names);

    // a block in no tree whose functions the pending function map indexed gives them to this namespace: if it is in no
    // tree either, it releases the entries when it is destroyed without being added (qore#9784)
    if (pns->pend_func_root && !getRoot()) {
        pend_func_root = pns->pend_func_root;
    }

    // assimilate pending functions; a function of the block that this namespace has is merged into the function of
    // this namespace, which the pending function map refers to from now on (qore#9784)
    {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        for (fl_map_t::const_iterator i = pns->func_list.begin(), e = pns->func_list.end(); i != e; ++i) {
            FunctionEntry* keep = func_list.findNode(i->first);
            if (keep) {
                rpriv->parseFunctionMerged(i->second, keep);
            }
        }
    }
    func_list.assimilate(pns->func_list, this, &pending_func_names);

    // Drop enum value namespaces for imported duplicate public enums before
    // namespace assimilation.  EnumList::assimilate() discards the redundant
    // enum declaration, and the generated EnumName::Member constants must be
    // discarded with it.
    if (imported) {
        EnumListIterator eli(pns->enumList);
        while (eli.next()) {
            QoreEnumDecl* existing = enumList.find(eli.getName());
            // EnumList::assimilate() keeps a public enum of an imported namespace in place of a public one that the
            // parse declares again, or refuses the redeclaration of another module's enum with other members or
            // values (q_inherited_api_redeclaration(), qore#8948, qore#9136, qore#9159): either way the parsed enum's
            // value namespace is dropped
            if (existing && qore_enum_decl_private::get(*existing)->isPublic() && eli.isPublic()) {
                pns->nsl.parseRemove(eli.getName(), nullptr);
            }
        }
    }

    // assimilate enums
    enumList.assimilate(pns->enumList, *this, &pending_enum_names, &pending_enum_exports);

    // assimilate typedefs with duplicate checking
    for (auto i = pns->typedefMap.begin(); i != pns->typedefMap.end();) {
        // check for duplicate typedef name
        typedef_map_t::iterator ti = typedefMap.find(i->first);
        if (ti != typedefMap.end()) {
            TypedefEntry* existing = ti->second;
            // a child Program can parse a user module that redeclares a public typedef inherited from the parent
            // Program: the inherited typedef is kept and the parsed one dropped, as given by
            // q_inherited_redeclaration() (qore#8975), which only typedefs use: a typedef of another module, or of code
            // outside a module redeclaring a module's typedef, is a duplicate (classes, constants and enums use
            // q_inherited_api_redeclaration(), qore#9136, qore#9159); a typedef that the Program's own source declared
            // is a duplicate
            QoreInheritedRedeclaration redecl = (imported && (existing->inherited || existing->mod_imported)
                    && existing->pub && i->second->pub)
                ? q_inherited_redeclaration(existing->getModuleName(), i->second->getModuleName())
                : QoreInheritedRedeclaration::DUPLICATE;
            if (redecl == QoreInheritedRedeclaration::DUPLICATE) {
                std::string nspath;
                getPath(nspath, true);
                parse_error(*i->second->loc, "typedef '%s' has already been defined in '%s'", i->first.c_str(),
                    nspath.c_str());
                delete i->second;
                i = pns->typedefMap.erase(i);
                continue;
            }
            // the redeclaration is compared with the inherited typedef once its type is resolved in this namespace
            // (parseCheckTypedefRedeclarations()); the record is made before the export is changed and the entry
            // moved, so that nothing can fail afterwards
            std::string redecl_name(i->first);
            q_reserve_one(pending_typedef_redecls);
            if (redecl == QoreInheritedRedeclaration::KEEP_EXPORT && !existing->redeclared_export) {
                // the Program declares the typedef, so it exports the inherited one as its own from now on; the
                // record for the rollback is made before the setting is changed, so that the change is always
                // recorded
                pending_typedef_exports.push_back(i->first);
                existing->redeclared_export = true;
            }
            std::unique_ptr<TypedefEntry> redecl_entry(i->second);
            i = pns->typedefMap.erase(i);
            // resolved in this namespace, as the namespace that the parse declared it in is deleted with the parse
            redecl_entry->parse_ns = this;
            pending_typedef_redecls.emplace_back(std::move(redecl_name), std::move(redecl_entry));
            continue;
        }
        // check for conflict with class name
        if (classList.find(i->first.c_str())) {
            parse_error(*i->second->loc, "typedef '%s' conflicts with existing class in namespace '%s::'",
                i->first.c_str(), name.c_str());
            delete i->second;
            i = pns->typedefMap.erase(i);
            continue;
        }
        // check for conflict with hashdecl name
        if (hashDeclList.find(i->first.c_str())) {
            parse_error(*i->second->loc, "typedef '%s' conflicts with existing hashdecl in namespace '%s::'",
                i->first.c_str(), name.c_str());
            delete i->second;
            i = pns->typedefMap.erase(i);
            continue;
        }
        // move typedef to this namespace, which declares it from now on
        i->second->parse_ns = this;
        typedefMap[i->first] = i->second;
        pending_typedef_names.push_back(i->first);
        i = pns->typedefMap.erase(i);
    }

    // assimilate pending global variable declarations
    //printd(5, "qore_ns_private::parseAssimilate() this: %p assimilating %p (%d + %d gvars)\n", this, pns, pend_gvblist.size(), pns->pend_gvblist.size());
    for (auto& i : pns->pend_gvblist) {
        pend_gvblist.push_back(i);
    }
    pns->pend_gvblist.zero();

    // assimilate sub namespaces
    //printd(5, "qore_ns_private::parseAssimilate() %p '%s' ans: %p '%s' psn->nsl.nsmap.size: %d\n", this, name.c_str(), ans, ans->getName(), (int)pns->nsl.nsmap.size());

    for (nsmap_t::iterator i = pns->nsl.nsmap.begin(), e = pns->nsl.nsmap.end(); i != e;) {
        assert(i->first == i->second->getName());

        // throw parse exception if name is already defined as a namespace or class
        QoreNamespace* ns = nsl.find(i->second->priv->name.c_str());

        if (ns) {
            nsmap_t::iterator ni = i;
            ++i;
            QoreNamespace* nns = ni->second;
            pns->nsl.nsmap.erase(ni);
            ns->priv->parseAssimilate(nns);
            continue;
        }

        if (classList.find(i->second->priv->name.c_str())) {
            parse_error(*i->second->priv->loc, "cannot add namespace '%s' to existing namespace '%s' because a class has already been defined with this name",
                        i->second->priv->name.c_str(), name.c_str());
        }
        ++i;
    }

    // assimilate target namespace list
    nsl.parseAssimilate(pns->nsl, this, &pending_ns_names);

    // nothing of the block is left: its functions and namespaces were moved or merged above, so the pending function
    // map refers to no entry of it (qore#9784)
    assert(pns->func_list.empty());
    assert(pns->nsl.nsmap.empty());

    // delete source namespace
    //printd(5, "qore_ns_private::parseAssimilate() %p '%s': ASSIMILATED %p '%s' deleting %p '%s'\n", this, name.c_str(), pns, pns->name.c_str(), ans, ans->getName());
}

void qore_ns_private::runtimeAssimilate(QoreNamespace* ans) {
    //printd(5, "qore_ns_private::runtimeAssimilate() this: %p '%s' pub: %d imported: %d ans->pub: %d ans->imported: %d\n", this, name.c_str(), pub, imported, ans->priv->pub, ans->priv->imported);
    // the source namespace is deleted on exit, unless declarations that conflict are left in it (see retained_ns)
    std::unique_ptr<QoreNamespace> ns_ptr(ans);

    qore_ns_private* pns = ans->priv;
    // make sure there are no objects in the pending lists in the namespace to be merged
    assert(pns->pend_gvblist.empty());

    // If a binary module is populating a builtin namespace shell previously created by importing a user module's
    // exports into this namespace (qore#8708), the namespace now holds the binary module's own builtin declarations
    if (builtin && imported && pns->builtin && !pns->imported) {
        imported = false;
    }
    for (const auto& m : pns->from_modules) {
        addModuleName(m);
    }
    if (pns->may_have_user_exports) {
        markMayHaveUserExports();
    }

    // assimilate constants
    constant.assimilate(pns->constant);

    // the merges of a namespace that is added at run time, which is not a parse: a declaration that the namespace
    // has, or that conflicts with one, is not added, and no parse error is raised (qore#7530)
    // assimilate classes
    classList.runtimeAssimilate(pns->classList, *this);

    // assimilate hashdecls
    hashDeclList.runtimeAssimilate(pns->hashDeclList, *this);

    // assimilate functions
    func_list.runtimeAssimilate(pns->func_list, this);

    // assimilate enums
    enumList.runtimeAssimilate(pns->enumList, *this);

    // assimilate typedefs (runtime - with conflict checking)
    for (auto& i : pns->typedefMap) {
        bool skip = false;
        // skip if typedef already exists
        if (typedefMap.find(i.first) != typedefMap.end()) {
            skip = true;
        }
        // skip if conflicts with existing class
        else if (classList.find(i.first.c_str())) {
            skip = true;
        }
        // skip if conflicts with existing hashdecl
        else if (hashDeclList.find(i.first.c_str())) {
            skip = true;
        }
        // skip if conflicts with existing enum
        else if (enumList.find(i.first.c_str())) {
            skip = true;
        }

        if (skip) {
            delete i.second;
        } else {
            i.second->parse_ns = this;
            typedefMap[i.first] = i.second;
        }
    }
    pns->typedefMap.clear();

    // a class handler that the namespace has is kept
    if (pns->class_handler && !class_handler) {
        class_handler = pns->class_handler;
        pns->class_handler = nullptr;
    }

    // assimilate target namespace list
    nsl.runtimeAssimilate(pns->nsl, this);

    // the declarations that conflicted are kept with this namespace, as the declarations that were added can use
    // their types (qore#7530)
    if (!pns->isEmpty()) {
        // this namespace owns it now: its parent namespace, if it was a subnamespace of a namespace that was added, is
        // deleted after the merge
        pns->parent = this;
        // it is a namespace of the same name added at the location of this one, so it has the path of this one
        // (qore#8785); its path was usually set from the same parent when it was added (qore_ns_private::addNamespace()
        // or, for a namespace below it, the recursion of updatePathRecursive()), but not if it was added to a
        // namespace in a module's namespace initialization and merged into another one added there with the same name
        // before that one got its final parent; updatePathRecursive() cannot be used, as it is not a namespace below
        // this one, and its namespaces were moved to this one above; it is not visible to other threads
        if (pns->path != path) {
            pns->path = path;
        }
        retained_ns.push_back(ns_ptr.get());
        ns_ptr.release();
    }
}

QoreClass* qore_ns_private::parseFindLocalClass(const char* cname) {
   return classList.find(cname);
}

QoreValue qore_ns_private::getConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
        const QoreProgramLocation* consumer_loc) {
    assert(!found);
    return constant.find(cname, typeInfo, found, consumer_loc);
}

QoreNamespace* qore_ns_private::resolveNameScope(const QoreProgramLocation* loc, const NamedScope& nscope) const {
   const QoreNamespace* sns = ns;

   // find namespace
   for (unsigned i = 0; i < (nscope.size() - 1); i++)
      if (!(sns = sns->priv->parseFindLocalNamespace(nscope[i]))) {
         parse_error(*loc, "namespace '%s' cannot be resolved while evaluating '%s' in constant declaration", nscope[i], nscope.ostr);
         return 0;
      }
   return (QoreNamespace* )sns;
}

const FunctionEntry* qore_ns_private::parseMatchFunctionEntry(const NamedScope& nscope, unsigned& match) const {
    assert(name == nscope.get(0));
    const QoreNamespace* fns = ns;

    assert(name == nscope[0]);

    // mark first namespace as matched
    if (!match)
        match = 1;

    // check for a match of the structure in this namespace
    for (unsigned i = 1; i < (nscope.size() - 1); i++) {
        //printd(5, "qore_ns_private::parseMatchFunctionEntry('%s') curr: %p '%s' element %d %s found: %p\n", nscope.ostr, fns, fns->getName(), i, nscope[i], fns->priv->parseFindLocalNamespace(nscope[i]));
        fns = fns->priv->parseFindLocalNamespace(nscope[i]);
        if (!fns)
            return nullptr;
        if (i >= match)
            match = i + 1;
    }

    return fns->priv->func_list.findNode(nscope.getIdentifier());
}

Var* qore_ns_private::runtimeMatchGlobalVar(const NamedScope& nscope, const qore_ns_private*& rns) const {
    assert(name == nscope[0]);

    rns = runtimeMatchNamespace(nscope, 1);
    return rns ? rns->var_list.runtimeFindVar(nscope.getIdentifier()) : nullptr;
}

const ConstantEntry* qore_ns_private::runtimeMatchNamespaceConstant(const NamedScope& nscope, const qore_ns_private*& rns) const {
    assert(name == nscope[0]);

    rns = runtimeMatchNamespace(nscope, 1);
    return rns ? rns->constant.findEntry(nscope.getIdentifier()) : nullptr;
}

const QoreClass* qore_ns_private::runtimeMatchClass(const NamedScope& nscope, const qore_ns_private*& rns) const {
    assert(name == nscope[0]);

    rns = runtimeMatchNamespace(nscope, 1);
    return rns ? rns->classList.find(nscope.getIdentifier()) : nullptr;
}

const qore_ns_private* qore_ns_private::runtimeMatchNamespace(const NamedScope& nscope, int offset) const {
    assert(name == nscope[0]);

    const QoreNamespace* fns = ns;
    // check for a match of the structure in this namespace
    for (unsigned i = 1; i < (nscope.size() - offset); ++i) {
        fns = fns->priv->nsl.find(nscope[i]);
        if (!fns) {
            return nullptr;
        }
    }
    return fns->priv;
}

const qore_ns_private* qore_ns_private::runtimeMatchAddClass(const NamedScope& nscope, bool& fnd) const {
    const qore_ns_private* fns = runtimeMatchNamespace(nscope, 1);
    if (!fns) {
        return nullptr;
    }
    if (!fnd) {
        fnd = true;
    }
    return fns->classList.find(nscope.getIdentifier()) ? nullptr : fns;
}

const TypedHashDecl* qore_ns_private::runtimeMatchHashDecl(const NamedScope& nscope, const qore_ns_private*& rns) const {
    rns = runtimeMatchNamespace(nscope, 1);
    return rns ? rns->hashDeclList.find(nscope.getIdentifier()) : nullptr;
}

const QoreEnumDecl* qore_ns_private::runtimeMatchEnum(const NamedScope& nscope, const qore_ns_private*& rns) const {
    rns = runtimeMatchNamespace(nscope, 1);
    return rns ? rns->enumList.find(nscope.getIdentifier()) : nullptr;
}

const FunctionEntry* qore_ns_private::runtimeMatchFunctionEntry(const NamedScope& nscope) const {
    const qore_ns_private* fns = runtimeMatchNamespace(nscope, 1);
    return fns ? fns->func_list.findNode(nscope.getIdentifier(), true) : nullptr;
}

const qore_ns_private* qore_ns_private::runtimeMatchAddFunction(const NamedScope& nscope, bool& fnd) const {
    const qore_ns_private* fns = runtimeMatchNamespace(nscope, 1);
    if (!fns) {
        return nullptr;
    }
    if (!fnd) {
        fnd = true;
    }
    return fns->func_list.find(nscope.getIdentifier(), false) ? nullptr : fns;
}

// qore_ns_private::parseMatchNamespace()
// will only be called if there is a match with the name and nscope.size() > 1
QoreNamespace* qore_ns_private::parseMatchNamespace(const NamedScope& nscope, unsigned& matched) const {
    printd(5, "qore_ns_private::parseMatchNamespace() this: %p ns: %p '%s' ns: %s matched: %d\n", this, ns, name.c_str(), nscope.ostr, matched);

    assert(nscope[0] == name);
    const QoreNamespace* fns = ns;

    // mark first namespace as matched
    if (!matched)
        matched = 1;

    // check for a match of the structure in this namespace
    for (unsigned i = 1; i < (nscope.size() - 1); i++) {
        fns = fns->priv->parseFindLocalNamespace(nscope[i]);
        if (!fns)
            break;
        if (i >= matched)
            matched = i + 1;
    }
    return const_cast<QoreNamespace*>(fns);
}

TypedHashDecl* qore_ns_private::parseMatchScopedHashDecl(const NamedScope& nscope, unsigned& matched) {
    printd(5, "qore_ns_private::parseMatchScopedHashDecl() this: %p ns: %p '%s' nscope='%s' matched: %d\n", this, ns, name.c_str(), nscope.ostr, matched);
    assert(nscope.size() > 1);

    if (nscope[0] != name) {
        QoreNamespace* fns = nsl.find(nscope[0]);
        return fns ? fns->priv->parseMatchScopedHashDecl(nscope, matched) : 0;
    }

    // mark first namespace as matched
    if (!matched)
        matched = 1;

    printd(5, "qore_ns_private::parseMatchScopedHashDecl() matched %s in %s\n", name.c_str(), nscope.ostr);

    QoreNamespace* fns = ns;

    // if we need to follow the namespaces, then do so
    if (nscope.size() > 2) {
        for (unsigned i = 1; i < (nscope.size() - 1); ++i) {
            fns = fns->priv->parseFindLocalNamespace(nscope[i]);
            if (!fns)
                return 0;
            if (i >= matched)
                matched = i + 1;
        }
    }
    return fns->priv->hashDeclList.find(nscope[nscope.size() - 1]);
}

const QoreEnumDecl* qore_ns_private::parseMatchScopedEnum(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    if (nscope[0] != name) {
        QoreNamespace* fns = nsl.find(nscope[0]);
        return fns ? fns->priv->parseMatchScopedEnum(nscope, matched) : nullptr;
    }

    // mark first namespace as matched
    if (!matched) {
        matched = 1;
    }

    QoreNamespace* fns = ns;

    // if we need to follow the namespaces, then do so
    if (nscope.size() > 2) {
        for (unsigned i = 1; i < (nscope.size() - 1); ++i) {
            fns = fns->priv->parseFindLocalNamespace(nscope[i]);
            if (!fns) {
                return nullptr;
            }
            if (i >= matched) {
                matched = i + 1;
            }
        }
    }
    return fns->priv->enumList.find(nscope[nscope.size() - 1]);
}

TypedefEntry* qore_ns_private::parseMatchScopedTypedef(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 1);

    if (nscope[0] != name) {
        QoreNamespace* fns = nsl.find(nscope[0]);
        return fns ? fns->priv->parseMatchScopedTypedef(nscope, matched) : nullptr;
    }

    // mark first namespace as matched
    if (!matched) {
        matched = 1;
    }

    QoreNamespace* fns = ns;

    // if we need to follow the namespaces, then do so
    if (nscope.size() > 2) {
        for (unsigned i = 1; i < (nscope.size() - 1); ++i) {
            fns = fns->priv->parseFindLocalNamespace(nscope[i]);
            if (!fns) {
                return nullptr;
            }
            if (i >= matched) {
                matched = i + 1;
            }
        }
    }
    return const_cast<TypedefEntry*>(fns->priv->findLocalTypedef(nscope[nscope.size() - 1]));
}

QoreClass* qore_ns_private::parseMatchScopedClass(const NamedScope& nscope, unsigned& matched) {
    //printd(5, "qore_ns_private::parseMatchScopedClass() this: %p ns: %p '%s' nscope='%s' matched: %d\n", this, ns, name.c_str(), nscope.ostr, matched);

    if (nscope[0] != name) {
        QoreNamespace* fns = nsl.find(nscope[0]);
        return fns ? fns->priv->parseMatchScopedClass(nscope, matched) : nullptr;
    }

    // mark first namespace as matched
    if (!matched)
        matched = 1;

    //printd(5, "qore_ns_private::parseMatchScopedClass() matched %s in %s\n", name.c_str(), nscope.ostr);

    QoreNamespace* fns = ns;

    // if we need to follow the namespaces, then do so
    if (nscope.size() > 2) {
        for (unsigned i = 1; i < (nscope.size() - 1); i++) {
            fns = fns->priv->parseFindLocalNamespace(nscope[i]);
            if (!fns)
                return nullptr;
            if (i >= matched)
                matched = i + 1;
        }
    }
    return fns->priv->findLoadClass(nscope[nscope.size() - 1]);
}

QoreClass* qore_ns_private::parseMatchScopedClassWithMethod(const NamedScope& nscope, unsigned& matched) {
    assert(nscope.size() > 2);
    assert(name == nscope.get(0));

    printd(5, "qore_ns_private::parseMatchScopedClassWithMethod() this: %p ns: %p '%s' class: %s (%s)\n", this, ns, name.c_str(), nscope[nscope.size() - 2], nscope.ostr);

    QoreNamespace* fns = ns;

    // mark first namespace as matched
    if (!matched) {
        matched = 1;
    }

    // search the rest of the namespaces
    for (unsigned i = 1; i < (nscope.size() - 2); i++) {
        fns = fns->priv->parseFindLocalNamespace(nscope[i]);
        if (!fns) {
            return 0;
        }
        if (i >= matched) {
            matched = i + 1;
        }
    }

    // now get class from final namespace
    return fns->priv->findLoadClass(nscope[nscope.size() - 2]);
}

const QoreClass* qore_ns_private::runtimeMatchScopedClassWithMethod(const NamedScope& nscope) const {
    assert(nscope.size() > 2);
    assert(name == nscope.get(0));

    printd(5, "qore_ns_private::runtimeMatchScopedClassWithMethod() this: %p ns: %p '%s' class: %s (%s)\n", this,
        ns, name.c_str(), nscope[nscope.size() - 2], nscope.ostr);

    const qore_ns_private* fns = runtimeMatchNamespace(nscope, 2);
    // now get class from final namespace
    return fns ? fns->classList.find(nscope[nscope.size() - 2]) : nullptr;
}

QoreValue qore_ns_private::parseResolveReferencedClassConstant(const QoreProgramLocation* loc, QoreClass* qc,
        const char* name, const QoreTypeInfo*& typeInfo, bool& found) {
    assert(!found);
    QoreValue rv = qore_class_private::parseFindConstantValue(qc, name, typeInfo, found, parse_get_class_priv(),
        loc);
    if (found) {
        // a reference that names a deprecated class (qore#95)
        qore_class_private::get(*qc)->parseCheckDeprecated(loc);
        return rv.refSelf();
    }
    const QoreClass* aqc;
    ClassAccess access;
    QoreVarInfo* vi = qore_class_private::parseFindStaticVar(qc, name, aqc, access, true);
    //printd(5, "qore_ns_private::parseResolveReferencedClassConstant() '%s' %p '%s' static var: %p\n", qc->getName(),
    //  qc, name, vi);
    if (vi) {
        qore_class_private::get(*qc)->parseCheckDeprecated(loc);
        typeInfo = vi->getTypeInfo();
        found = true;
        return new StaticClassVarRefNode(loc, name, *qc, *vi);
    }
    return QoreValue();
}

QoreValue qore_ns_private::parseMatchScopedConstantValue(const NamedScope& nscope, unsigned& matched,
        const QoreTypeInfo*& typeInfo, bool& found, const QoreProgramLocation* consumer_loc) {
    assert(!found);
    printd(5, "qore_ns_private::parseMatchScopedConstantValue) trying to find %s in %s\n", nscope.getIdentifier(),
        name.c_str());

    assert(nscope[0] == name);

    // mark first namespace as matched
    if (!matched)
        matched = 1;

    const QoreNamespace* fns = ns;

    // if we need to follow the namespaces, then do so
    if (nscope.size() > 2) {
        unsigned last = nscope.size() - 1;
        for (unsigned i = 1; i < last; i++) {
            const char* oname = nscope[i];
            const QoreNamespace* nns = fns->priv->parseFindLocalNamespace(oname);
            if (!nns) {
                // if we are on the last element before the constant in the namespace path list,
                // then check for a class constant
                if (i == (last - 1)) {
                    QoreClass* qc = fns->priv->parseFindLocalClass(oname);
                    return qc
                        ? qore_class_private::parseFindLocalConstantValue(qc, nscope.getIdentifier(), typeInfo,
                            found, consumer_loc)
                        : QoreValue();
                }
                return QoreValue();
            }
            fns = nns;
            if (i >= matched)
                matched = i + 1;
        }
    }

    return fns->priv->getConstantValue(nscope.getIdentifier(), typeInfo, found, consumer_loc);
}

QoreValue qore_ns_private::parseCheckScopedReference(const QoreProgramLocation* loc, const NamedScope& nsc,
        unsigned& matched, const QoreTypeInfo*& typeInfo, bool& found, bool abr) const {
    assert(!found);
    const QoreNamespace* pns = ns;

    matched = 1;

    // follow the namespaces
    unsigned last = nsc.size() - 1;
    for (unsigned i = 1; i < last; ++i) {
        QoreNamespace* nns = pns->priv->parseFindLocalNamespace(nsc.get(i));

        if (!nns) {
            // if we have matched all namespaces except the last one, check if it's a class
            // and try to resolve a class constant or static class variable
            if (i == (last - 1)) {
                const char* cname = nsc.get(last - 1);
                QoreClass* qc = pns->priv->parseFindLocalClass(cname);
                //printd(5, "qore_ns_private::parseCheckScopedReference() this: %p '%s' nsc: %s checking for class "
                //    "'%s' qc: %p\n", this, name.c_str(), nsc.ostr, cname, qc);
                if (qc) {
                    return parseResolveReferencedClassConstant(loc, qc, nsc.getIdentifier(), typeInfo, found);
                }
            }
            return QoreValue();
        }

        pns = nns;
        if (i >= matched)
            matched = i + 1;
    }

    // matched all namespaces, now try to find a constant
    QoreValue rv = pns->priv->parseFindLocalConstantValue(nsc.getIdentifier(), typeInfo, found, loc);
    if (!found && abr) {
        Var* v = pns->priv->var_list.parseFindVar(nsc.getIdentifier());
        if (v) {
            typeInfo = v->getTypeInfo();
            found = true;
            return new GlobalVarRefNode(loc, strdup(nsc.ostr), v);
        }
    }

    return found ? rv.refSelf() : QoreValue();
}

QoreValue qore_ns_private::parseFindLocalConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
        const QoreProgramLocation* consumer_loc) {
    assert(!found);
    return constant.find(cname, typeInfo, found, consumer_loc);
}

QoreNamespace* qore_ns_private::parseFindLocalNamespace(const char* nname) {
    return nsl.find(nname);
}

QoreValue qore_ns_private::setKeyValue(const std::string& key, QoreValue val) {
    // ensure atomicity when reading from or writing to kvmap
    AutoLocker al(kvlck);

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        QoreValue rv = i->second;
        i->second = val;
        return rv;
    }
    kvmap.insert(i, kvmap_t::value_type(key, val));
    return QoreValue();
}

QoreValue qore_ns_private::setKeyValueIfNotSet(const std::string& key, QoreValue val) {
    // ensure atomicity when reading from or writing to kvmap
    AutoLocker al(kvlck);

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        if (i->second) {
            return val;
        }
        i->second = val;
        return QoreValue();
    }
    kvmap.insert(i, kvmap_t::value_type(key, val));
    return QoreValue();
}

bool qore_ns_private::setKeyValueIfNotSet(const std::string& key, const char* val) {
    // ensure atomicity when reading from or writing to kvmap
    AutoLocker al(kvlck);

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        if (!i->second) {
            i->second = new QoreStringNode(val);
            return true;
        }
        return false;
    }
    kvmap.insert(i, kvmap_t::value_type(key, new QoreStringNode(val)));
    return true;
}

QoreValue qore_ns_private::getReferencedKeyValue(const std::string& key) const {
    // ensure atomicity when reading from or writing to kvmap
    AutoLocker al(kvlck);

    kvmap_t::const_iterator i = kvmap.find(key);
    if (i == kvmap.end()) {
        return QoreValue();
    }
    return i->second.refSelf();
}

QoreValue qore_ns_private::getReferencedKeyValue(const char* key) const {
    // ensure atomicity when reading from or writing to kvmap
    AutoLocker al(kvlck);

    kvmap_t::const_iterator i = kvmap.find(key);
    if (i == kvmap.end()) {
        return QoreValue();
    }
    return i->second.refSelf();
}

QoreNamespaceIterator::QoreNamespaceIterator(QoreNamespace& ns) : priv(new QorePrivateNamespaceIterator(qore_ns_private::get(ns))) {
}

QoreNamespaceIterator::~QoreNamespaceIterator() {
    delete priv;
}

bool QoreNamespaceIterator::next() {
    return priv->next();
}

QoreNamespace* QoreNamespaceIterator::operator->() {
    return priv->get()->ns;
}

QoreNamespace* QoreNamespaceIterator::operator*() {
    return priv->get()->ns;
}

const QoreNamespace* QoreNamespaceIterator::operator->() const {
    return priv->get()->ns;
}

const QoreNamespace* QoreNamespaceIterator::operator*() const {
    return priv->get()->ns;
}

QoreNamespace& QoreNamespaceIterator::get() {
    return *priv->get()->ns;
}

const QoreNamespace& QoreNamespaceIterator::get() const {
    return *priv->get()->ns;
}

QoreNamespaceConstIterator::QoreNamespaceConstIterator(const QoreNamespace& ns) : priv(new QorePrivateNamespaceIterator(const_cast<qore_ns_private*>(qore_ns_private::get(ns)))) {
}

QoreNamespaceConstIterator::~QoreNamespaceConstIterator() {
    delete priv;
}

bool QoreNamespaceConstIterator::next() {
    return priv->next();
}

const QoreNamespace* QoreNamespaceConstIterator::operator->() const {
    return priv->get()->ns;
}

const QoreNamespace* QoreNamespaceConstIterator::operator*() const {
    return priv->get()->ns;
}

const QoreNamespace& QoreNamespaceConstIterator::get() const {
    return *priv->get()->ns;
}

//! returns the namespaces of a namespace map in the order in which they were declared (issue #7171)
std::vector<QoreNamespace*> qore_namespaces_in_declaration_order(const nsmap_t& m) {
    return qore_decl_ordered<nsmap_t, QoreNamespace*>(m, [](const QoreNamespace* n) {
        return qore_ns_private::get(*n)->decl_seq;
    });
}

class qore_namespace_namespace_iterator {
public:
    DLLLOCAL qore_namespace_namespace_iterator(const qore_ns_private* ns)
            : v(qore_namespaces_in_declaration_order(ns->nsl.nsmap)) {
    }

    DLLLOCAL bool next() {
        if (!started) {
            started = true;
            i = 0;
        } else if (i < v.size()) {
            ++i;
        }
        return i < v.size();
    }

    const QoreNamespace& get() const {
        assert(started && i < v.size());
        assert(v[i]);
        return *v[i];
    }

private:
    //! the namespaces in the order of their declaration
    std::vector<QoreNamespace*> v;
    size_t i = 0;
    bool started = false;
};

QoreNamespaceNamespaceIterator::QoreNamespaceNamespaceIterator(const QoreNamespace& ns) : priv(new qore_namespace_namespace_iterator(qore_ns_private::get(ns))) {
}

QoreNamespaceNamespaceIterator::~QoreNamespaceNamespaceIterator() {
    delete priv;
}

bool QoreNamespaceNamespaceIterator::next() {
    return priv->next();
}

const QoreNamespace& QoreNamespaceNamespaceIterator::get() const {
    return priv->get();
}

class qore_namespace_function_iterator {
public:
    DLLLOCAL qore_namespace_function_iterator(const qore_ns_private* ns)
            : v(ns->func_list.getEntriesInDeclarationOrder()) {
    }

    DLLLOCAL bool next() {
        if (!started) {
            started = true;
            i = 0;
        } else if (i < v.size()) {
            ++i;
        }
        return i < v.size();
    }

    const QoreExternalFunction& get() const {
        assert(started && i < v.size());
        assert(v[i]->getFunction());
        return *reinterpret_cast<const QoreExternalFunction*>(v[i]->getFunction());
    }

private:
    //! the function entries in the order of their declaration (issue #7171)
    std::vector<FunctionEntry*> v;
    size_t i = 0;
    bool started = false;
};

QoreNamespaceFunctionIterator::QoreNamespaceFunctionIterator(const QoreNamespace& ns) : priv(new qore_namespace_function_iterator(qore_ns_private::get(ns))) {
}

QoreNamespaceFunctionIterator::~QoreNamespaceFunctionIterator() {
    delete priv;
}

bool QoreNamespaceFunctionIterator::next() {
    return priv->next();
}

const QoreExternalFunction& QoreNamespaceFunctionIterator::get() const {
    return priv->get();
}

class qore_namespace_constant_iterator {
public:
    DLLLOCAL qore_namespace_constant_iterator(const qore_ns_private* ns) :
        ns(ns), i(ns->constant.cnemap.end()) {
    }

    DLLLOCAL bool next() {
        if (i == ns->constant.cnemap.end()) {
            i = ns->constant.cnemap.begin();
        } else {
            ++i;
        }
        return (i != ns->constant.cnemap.end());
    }

    const QoreExternalConstant& get() const {
        assert(i != ns->constant.cnemap.end());
        assert(i->second);
        return *reinterpret_cast<const QoreExternalConstant*>(i->second);
    }

private:
    const qore_ns_private* ns;
    cnemap_t::const_iterator i;
};

QoreNamespaceConstantIterator::QoreNamespaceConstantIterator(const QoreNamespace& ns)
        : priv(new qore_namespace_constant_iterator(qore_ns_private::get(ns))) {
}

QoreNamespaceConstantIterator::~QoreNamespaceConstantIterator() {
    delete priv;
}

bool QoreNamespaceConstantIterator::next() {
    return priv->next();
}

const QoreExternalConstant& QoreNamespaceConstantIterator::get() const {
    return priv->get();
}

QoreNamespaceClassIterator::QoreNamespaceClassIterator(const QoreNamespace& ns)
        : priv(new ConstClassListIterator(qore_ns_private::get(ns)->classList)) {
}

QoreNamespaceClassIterator::~QoreNamespaceClassIterator() {
    delete priv;
}

bool QoreNamespaceClassIterator::next() {
    return priv->next();
}

const QoreClass& QoreNamespaceClassIterator::get() const {
    return *priv->get();
}

class qore_namespace_globalvar_iterator {
public:
    DLLLOCAL qore_namespace_globalvar_iterator(const qore_ns_private* ns) :
        ns(ns), i(ns->var_list.vmap.end()) {
    }

    DLLLOCAL bool next() {
        if (i == ns->var_list.vmap.end()) {
            i = ns->var_list.vmap.begin();
        } else {
            ++i;
        }
        return (i != ns->var_list.vmap.end());
    }

    const QoreExternalGlobalVar& get() const {
        assert(i != ns->var_list.vmap.end());
        assert(i->second);
        return *reinterpret_cast<const QoreExternalGlobalVar*>(i->second);
    }

private:
    const qore_ns_private* ns;
    map_var_t::const_iterator i;
};

QoreNamespaceGlobalVarIterator::QoreNamespaceGlobalVarIterator(const QoreNamespace& ns) : priv(new qore_namespace_globalvar_iterator(qore_ns_private::get(ns))) {
}

QoreNamespaceGlobalVarIterator::~QoreNamespaceGlobalVarIterator() {
    delete priv;
}

bool QoreNamespaceGlobalVarIterator::next() {
    return priv->next();
}

const QoreExternalGlobalVar& QoreNamespaceGlobalVarIterator::get() const {
    return priv->get();
}

QoreNamespaceTypedHashIterator::QoreNamespaceTypedHashIterator(const QoreNamespace& ns) : priv(new ConstHashDeclListIterator(qore_ns_private::get(ns)->hashDeclList)) {
}

QoreNamespaceTypedHashIterator::~QoreNamespaceTypedHashIterator() {
    delete priv;
}

bool QoreNamespaceTypedHashIterator::next() {
    return priv->next();
}

const TypedHashDecl& QoreNamespaceTypedHashIterator::get() const {
    return *priv->get();
}

QoreNamespaceEnumIterator::QoreNamespaceEnumIterator(const QoreNamespace& ns) : priv(new ConstEnumListIterator(qore_ns_private::get(ns)->enumList)) {
}

QoreNamespaceEnumIterator::~QoreNamespaceEnumIterator() {
    delete priv;
}

bool QoreNamespaceEnumIterator::next() {
    return priv->next();
}

const QoreEnumDecl& QoreNamespaceEnumIterator::get() const {
    return *priv->get();
}

void qore_ns_private::getRollbackTypeOwners(std::vector<QoreTypeOwner*>& owners) {
    for (const std::string& name : pending_class_names) {
        QoreClass* qc = classList.find(name.c_str());
        qore_class_private* priv = qc ? qore_class_private::get(*qc) : nullptr;
        if (priv && !priv->type_owner.isTypeOwnerSystem()) {
            owners.push_back(&priv->type_owner);
        }
    }
    for (const std::string& name : pending_hashdecl_names) {
        if (TypedHashDecl* hd = hashDeclList.find(name.c_str())) {
            typed_hash_decl_private* priv = typed_hash_decl_private::get(*hd);
            if (!priv->type_owner.isTypeOwnerSystem()) {
                owners.push_back(&priv->type_owner);
            }
        }
    }
    for (const std::string& name : pending_enum_names) {
        if (QoreEnumDecl* ed = enumList.find(name.c_str())) {
            qore_enum_decl_private* priv = qore_enum_decl_private::get(*ed);
            if (!priv->type_owner.isTypeOwnerSystem()) {
                owners.push_back(&priv->type_owner);
            }
        }
    }
    std::set<std::string> added(pending_ns_names.begin(), pending_ns_names.end());
    for (auto& i : nsl.nsmap) {
        if (added.count(i.first)) {
            qore_ns_private::get(*i.second)->getTypeOwners(owners);
        } else {
            qore_ns_private::get(*i.second)->getRollbackTypeOwners(owners);
        }
    }
}

void qore_ns_private::getTypeOwners(std::vector<QoreTypeOwner*>& owners) {
    {
        ClassListIterator i(classList);
        while (i.next()) {
            qore_class_private* priv = qore_class_private::get(*i.get());
            if (priv && !priv->type_owner.isTypeOwnerSystem()) {
                owners.push_back(&priv->type_owner);
            }
        }
    }
    {
        HashDeclListIterator i(hashDeclList);
        while (i.next()) {
            typed_hash_decl_private* priv = typed_hash_decl_private::get(*i.get());
            if (!priv->type_owner.isTypeOwnerSystem()) {
                owners.push_back(&priv->type_owner);
            }
        }
    }
    {
        EnumListIterator i(enumList);
        while (i.next()) {
            qore_enum_decl_private* priv = qore_enum_decl_private::get(*i.get());
            if (!priv->type_owner.isTypeOwnerSystem()) {
                owners.push_back(&priv->type_owner);
            }
        }
    }
    for (auto& i : nsl.nsmap) {
        qore_ns_private::get(*i.second)->getTypeOwners(owners);
    }
    // the namespaces that a run-time merge kept are freed with this one, and the declarations that a binary module
    // added to the Program in them are mortal (qore#7530, qore#7540)
    for (QoreNamespace* rns : retained_ns) {
        qore_ns_private::get(*rns)->getTypeOwners(owners);
    }
}
