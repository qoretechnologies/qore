cmake_minimum_required(VERSION 3.14)

# Do this before project() and its toolchain/dependency-provider hooks can discover packages.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/QoreResetPackageRedirects.cmake")

# NOTE: Qore should always use semantic versioning: https://semver.org/
set(VERSION_MAJOR 3)
set(VERSION_MINOR 0)
set(VERSION_SUB 0)
#set(VERSION_PATCH 0)

# set policy for interperting unquoted variables
if (POLICY CMP0054)
    cmake_policy(SET CMP0054 NEW)
endif()
# support <pkg>_ROOT in find_package
if (POLICY CMP0074)
    cmake_policy(SET CMP0074 NEW)
endif()
# enable RPATH in macos bins (OS requires this in any case)
if (POLICY CMP0042)
    cmake_policy(SET CMP0042 NEW)
endif()

project(qore-language)

# Give the files extracted from a dependency's source tarball the extraction time, not the archive's
# timestamps, so that updating a dependency to a new version rebuilds all of its objects in an existing
# build directory; with archive timestamps, sources older than the objects built from the previous
# version are not recompiled, and the library mixes objects from both versions
set(QORE_FETCHCONTENT_URL_OPTIONS)
if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
    list(APPEND QORE_FETCHCONTENT_URL_OPTIONS DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
endif()

set(QORE_FETCHCONTENT_EXCLUDE_FROM_ALL)
if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.28")
    list(APPEND QORE_FETCHCONTENT_EXCLUDE_FROM_ALL EXCLUDE_FROM_ALL)
endif()

# On macOS, auto-detect package manager prefixes for find_package() calls.
# MacPorts (/opt/local) is preferred; Homebrew is added after.
if (APPLE)
    if (IS_DIRECTORY /opt/local)
        list(APPEND CMAKE_PREFIX_PATH /opt/local)
    endif()
    execute_process(
        COMMAND brew --prefix
        OUTPUT_VARIABLE _brew_prefix
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _brew_result
    )
    if (_brew_result EQUAL 0 AND _brew_prefix)
        list(APPEND CMAKE_PREFIX_PATH "${_brew_prefix}")
        # ICU is keg-only in Homebrew, so add its prefix explicitly for
        # find_package(ICU) and pkg-config based discovery.
        execute_process(
            COMMAND brew --prefix icu4c
            OUTPUT_VARIABLE _brew_icu_prefix
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _brew_icu_result
        )
        if (_brew_icu_result EQUAL 0 AND _brew_icu_prefix)
            list(APPEND CMAKE_PREFIX_PATH "${_brew_icu_prefix}")
        endif()
    endif()
endif()

option(SINGLE_COMPILATION_UNIT
       "Build libqore as a single compilation unit for faster builds"
       ON)

set(SINGLE_COMPILATION_UNIT_CHUNKS 1 CACHE STRING
    "With SINGLE_COMPILATION_UNIT: split libqore into this many unity chunks compiled in parallel (1 = one single compilation unit; see cmake/QoreScuChunks.cmake)")
if (NOT SINGLE_COMPILATION_UNIT_CHUNKS MATCHES "^[1-9][0-9]?[0-9]?$" OR SINGLE_COMPILATION_UNIT_CHUNKS GREATER 256)
    message(FATAL_ERROR "SINGLE_COMPILATION_UNIT_CHUNKS must be a positive integer, got '${SINGLE_COMPILATION_UNIT_CHUNKS}'")
endif ()
if (SINGLE_COMPILATION_UNIT_CHUNKS GREATER 1 AND NOT SINGLE_COMPILATION_UNIT)
    message(WARNING "SINGLE_COMPILATION_UNIT_CHUNKS=${SINGLE_COMPILATION_UNIT_CHUNKS} is ignored because SINGLE_COMPILATION_UNIT is OFF")
endif ()

# qore#7780: the single compilation unit of a debug build needs about 16 GB of memory to compile; split, each part
# needs about 9 GB, and the parts compile one after the other, so that a parallel build needs no more
option(SINGLE_COMPILATION_UNIT_SPLIT
       "With SINGLE_COMPILATION_UNIT and one chunk: compile the call path, the rest and (in Debug) debug builtins one after the other to limit peak memory (see cmake/QoreScuChunks.cmake)"
       OFF)
if (SINGLE_COMPILATION_UNIT_SPLIT AND (NOT SINGLE_COMPILATION_UNIT OR SINGLE_COMPILATION_UNIT_CHUNKS GREATER 1))
    message(WARNING "SINGLE_COMPILATION_UNIT_SPLIT is ignored without SINGLE_COMPILATION_UNIT or with SINGLE_COMPILATION_UNIT_CHUNKS > 1")
    set(SINGLE_COMPILATION_UNIT_SPLIT OFF)
endif ()

option(SINGLE_COMPILATION_UNIT_SPLIT_PARALLEL
       "Allow both split Release units to compile together on a high-memory builder"
       OFF)

option(QORE_COMPILE_RACE_GUARD
       "Compile libqore through tools/compile-race-guard.py, so that a source edited while its object compiles (minutes for a single compilation unit) is compiled again by the next build (see design/compile-race-guard.md)"
       ON)

option(ENABLE_ALLOC_TRACKING
       "Enable malloc/free interposer for memory leak tracking (adds overhead to all allocations; debug only)"
       OFF)

option(QORE_OPTIMIZE_DEBUG_BUILDS
       "Use debug-friendly compiler optimization for debug builds"
       ON)

option(QORE_BUILD_AOT_MODULES
       "Build AOT-compiled .qmod artifacts alongside each user module via qcc"
       ON)
set(QORE_AOT_MODULE_OPT_LEVEL "3" CACHE STRING "Optimization level (0-3) for AOT user modules")
# qcc -g for the AOT user modules (qore#7676): debug support that costs performance, so never on by default, in any
# build type
option(QORE_QMOD_DEBUGGING
       "Compile the AOT user modules with debugging (qcc -g): their calls report entry and exit to any debugger"
       OFF)
# the optional-module variants of the AOT user modules (qore#7005): <module>.without-<name>.qmod, compiled without an
# optional module that the module requests with %try-module, which the module loader uses when that module is missing
option(QORE_QMOD_OPTIONAL_VARIANTS
       "Compile the optional-module variants of the AOT user modules (without the modules of QORE_QMOD_OPTIONAL_VARIANT_MODULES)"
       ON)
set(QORE_QMOD_OPTIONAL_VARIANT_MODULES "xml;msgpack" CACHE STRING
    "The optional modules that the AOT user modules that request them with %try-module get variants without")

option(QORE_REQUIRE_SYSTEM_DEPENDENCIES
       "Require installed dependencies instead of downloading and bundling fallback sources"
       OFF)

option(QORE_STACK_USAGE_REPORT
       "Compile libqore with -fstack-usage for tools/check-stack-usage.py (frame sizes of the per-call path)"
       OFF)

option(QORE_INSTALL_DEPENDS_ON_ALL
       "Make the install target build the all target before installing"
       OFF)
if (NOT QORE_INSTALL_DEPENDS_ON_ALL)
    set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY TRUE)
endif()

STRING(LENGTH ${VERSION_MINOR} MINOR_LEN)
if (${MINOR_LEN} EQUAL 1)
    set(VERSION_FORMATTED_MINOR 0${VERSION_MINOR})
else()
    set(VERSION_FORMATTED_MINOR ${VERSION_MINOR})
endif()
STRING(LENGTH ${VERSION_SUB} SUB_LEN)
if (${SUB_LEN} EQUAL 1)
    set(VERSION_FORMATTED_SUB 0${VERSION_SUB})
else()
    set(VERSION_FORMATTED_SUB ${VERSION_SUB})
endif()

if(DEFINED VERSION_PATCH)
    set(VERSION ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_SUB}.${VERSION_PATCH})
else()
    set(VERSION ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_SUB})
    set(VERSION_PATCH 0)
endif()

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "release")
endif (NOT CMAKE_BUILD_TYPE)
string(TOLOWER ${CMAKE_BUILD_TYPE} QORE_BUILD_TYPE_LWR)
if (${QORE_BUILD_TYPE_LWR} MATCHES "debug")
    add_definitions(-DDEBUG)
    if (QORE_OPTIMIZE_DEBUG_BUILDS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -Og")
        set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Og")
    endif ()
else ()
    add_definitions(-DNDEBUG)
endif ()

include_directories(BEFORE ${CMAKE_SOURCE_DIR}/include)
include_directories(BEFORE ${CMAKE_BINARY_DIR}/include/)
include_directories(BEFORE ${CMAKE_BINARY_DIR})

# NaN-boxing in QoreValue stores doubles, integers, and pointers in a single uint64_t field using
# bit-pattern manipulation. GCC/Clang strict aliasing optimizations can miscompile reads and writes
# through QoreValue pointers, causing incorrect behavior (e.g., member variable increments by 2
# instead of 1). This flag is required for correctness with NaN-boxing type-punning.
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-strict-aliasing")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fno-strict-aliasing")
endif()

find_package(Java)

if (DEFINED ENV{DOXYGEN_EXECUTABLE})
    set(DOXYGEN_EXECUTABLE $ENV{DOXYGEN_EXECUTABLE})
endif()

# simulate QoreConfig
set(QORE_QDX_EXECUTABLE "${CMAKE_SOURCE_DIR}/doxygen/qdx")
set(QORE_QJAR_EXECUTABLE "${CMAKE_SOURCE_DIR}/doxygen/qjar")
set(QORE_INTERPRETER "$<TARGET_FILE:qore>")
set(QORE_BINARY_MODULE_DIRS "")
file(GLOB QORE_BINARY_MODULE_SOURCE_DIRS LIST_DIRECTORIES true "${CMAKE_SOURCE_DIR}/modules/*")
foreach(mod_dir ${QORE_BINARY_MODULE_SOURCE_DIRS})
    if (IS_DIRECTORY ${mod_dir})
        get_filename_component(mod_name ${mod_dir} NAME)
        list(APPEND QORE_BINARY_MODULE_DIRS "${CMAKE_BINARY_DIR}/modules/${mod_name}")
    endif ()
endforeach ()
set(QORE_QDX_COMMAND ${QORE_INTERPRETER} ${QORE_QDX_EXECUTABLE})
set(QORE_QJAR_COMMAND ${QORE_INTERPRETER} ${QORE_QJAR_EXECUTABLE})
# simulate QoreConfig

include("${CMAKE_SOURCE_DIR}/cmake/QoreMacros.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/QoreMacrosIntern.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/QoreCompileRaceGuard.cmake")
set(CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)

# The third-party source archives that the build may download, with their pinned versions and SHA-256 checksums, are
# listed in cmake/third-party-sources.cmake; set QORE_THIRD_PARTY_MIRROR to download them from a mirror first
include(QoreThirdPartySources)

include(CheckIncludeFiles)
include(GNUInstallDirs)

set(QORE_INSTALL_COMPONENT_BOOTSTRAP qore-bootstrap)
set(QORE_INSTALL_COMPONENT_QLIB_AOT qore-qlib-aot)
set(QORE_BINARY_MODULE_INSTALL_COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
set(QORE_QM_SOURCE_INSTALL_COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
set(QORE_QMOD_INSTALL_COMPONENT ${QORE_INSTALL_COMPONENT_QLIB_AOT})

# issue #2994: ensure that the arch-specific libdir is used on Debian/Ubuntu
check_libdir_arch()

set(prefix ${CMAKE_INSTALL_PREFIX})
set(exec_prefix ${CMAKE_INSTALL_PREFIX})
set(myprefix ${CMAKE_INSTALL_PREFIX})
set(includedir ${CMAKE_INSTALL_FULL_INCLUDEDIR})
set(libdir ${CMAKE_INSTALL_FULL_LIBDIR})

if (WIN32 OR MSYS OR MINGW)
    set(MODULE_DIR lib/qore-modules)
    set(MODULE_VER_DIR ${MODULE_DIR}/${VERSION})
    set(USER_MODULE_DIR share/qore-modules)
    set(USER_MODULE_VER_DIR ${USER_MODULE_DIR}/${VERSION})
    add_definitions(-DMODULES_RELATIVE_PATH)
else (WIN32 OR MSYS or MINGW)
    set(MODULE_DIR ${CMAKE_INSTALL_FULL_LIBDIR}/qore-modules)
    set(MODULE_VER_DIR ${MODULE_DIR}/${VERSION})
    set(USER_MODULE_DIR ${CMAKE_INSTALL_FULL_DATADIR}/qore-modules/)
    set(USER_MODULE_VER_DIR ${USER_MODULE_DIR}${VERSION})
endif (WIN32 OR MSYS OR MINGW)

include(cmake/QoreExternalModuleDirs.cmake)
qore_build_module_path(QORE_MODULE_DIR_FOR_DOCS "${CMAKE_SOURCE_DIR}/qlib" ${QORE_BINARY_MODULE_DIRS})

# Install directory for native Qore i18n catalogs.
#
# This must be defined here, with the other install directories, because it is consumed far
# below by both add_subdirectory(modules/i18n) -- which bakes it into the i18n module as the
# compiled-in default catalog search path -- and by the configure_file() that generates
# QoreConfig.cmake for external modules.  Defining it after those uses left it empty on the
# *first* configure of a build tree (the CACHE entry only becomes visible to a later
# configure run), so a from-scratch build produced an i18n module with no default catalog
# path and a QoreConfig.cmake whose empty QORE_CATALOG_DIR made every external module that
# ships catalogs fail to configure.
set(QORE_CATALOG_DIR ${CMAKE_INSTALL_FULL_DATADIR}/qore/i18n CACHE PATH
    "Install directory for native Qore i18n catalogs")

# The install destinations of the modules and catalogs, relative to the install prefix where the absolute directories
# above are below the configured prefix, so that "cmake --install --prefix <dir>" relocates the installation; a
# directory configured outside the prefix stays absolute (qore#7849).  On Unix, libqore uses these prefix-relative
# paths to resolve standard module directories from its loaded library location when relocated, while keeping any
# directory configured outside the prefix absolute (qore#8434).
include(${CMAKE_SOURCE_DIR}/cmake/QoreInstallRelativeDir.cmake)
qore_install_relative_dir(QORE_INSTALL_LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
qore_install_relative_dir(QORE_INSTALL_MODULE_DIR "${MODULE_DIR}")
qore_install_relative_dir(QORE_INSTALL_MODULE_VER_DIR "${MODULE_VER_DIR}")
qore_install_relative_dir(QORE_INSTALL_USER_MODULE_DIR "${USER_MODULE_DIR}")
qore_install_relative_dir(QORE_INSTALL_USER_MODULE_VER_DIR "${USER_MODULE_VER_DIR}")
qore_install_relative_dir(QORE_CATALOG_INSTALL_DIR "${QORE_CATALOG_DIR}")
# The install marker (qore#8434): "cmake --install" (and every package built with it) writes it beside the installed
# libqore; libqore takes the directories of a relocated installation from its location only when the marker beside the
# real path of the loaded library names this version and library directory (see qore_relocated_dirs.h).  A build tree
# never has it: the file is generated under another name, in a directory that holds no library, and renamed when it
# is installed.
set(QORE_LIBQORE_SOVERSION 20)
set(QORE_INSTALL_MARKER_NAME "libqore-${QORE_LIBQORE_SOVERSION}.install")
file(WRITE "${CMAKE_BINARY_DIR}/cmake/install/qore-install-marker.in"
    "qore-install 1 ${VERSION} ${QORE_INSTALL_LIBDIR}\n")
configure_file("${CMAKE_BINARY_DIR}/cmake/install/qore-install-marker.in"
    "${CMAKE_BINARY_DIR}/cmake/install/qore-install-marker" COPYONLY)
# the install directory of the binary modules of the source tree (the macros of QoreMacros.cmake); an external module
# gets the absolute one from QoreConfig.cmake
set(QORE_MODULES_DIR "${QORE_INSTALL_MODULE_DIR}")

get_module_api_versions()

set(LIBQORE_QPP_SRC
    lib/QC_AbstractSmartLock.qpp
    lib/QC_AbstractThreadResource.qpp
    lib/QC_AutoGate.qpp
    lib/QC_AutoLock.qpp
    lib/QC_ThreadCapabilityScope.qpp
    lib/QC_AutoReadLock.qpp
    lib/QC_AutoWriteLock.qpp
    lib/QC_Condition.qpp
    lib/QC_Counter.qpp
    lib/QC_LazySharedValue.qpp
    lib/QC_LazySharedMap.qpp
    lib/QC_Channel.qpp
    lib/QC_ChannelIterator.qpp
    lib/QC_Future.qpp
    lib/QC_FutureImpl.qpp
    lib/QC_Promise.qpp
    lib/QC_Semaphore.qpp
    lib/QC_AutoSemaphore.qpp
    lib/QC_CancellationScope.qpp
    lib/QC_WaitGroup.qpp
    lib/QC_AbstractIterator.qpp
    lib/QC_AbstractQuantifiedIterator.qpp
    lib/QC_AbstractBidirectionalIterator.qpp
    lib/QC_AbstractQuantifiedBidirectionalIterator.qpp
    lib/QC_ListIterator.qpp
    lib/QC_ListReverseIterator.qpp
    lib/QC_HashIterator.qpp
    lib/QC_HashReverseIterator.qpp
    lib/QC_HashKeyIterator.qpp
    lib/QC_HashKeyReverseIterator.qpp
    lib/QC_HashPairIterator.qpp
    lib/QC_HashPairReverseIterator.qpp
    lib/QC_ObjectIterator.qpp
    lib/QC_ObjectReverseIterator.qpp
    lib/QC_ObjectKeyIterator.qpp
    lib/QC_ObjectKeyReverseIterator.qpp
    lib/QC_ObjectPairIterator.qpp
    lib/QC_ObjectPairReverseIterator.qpp
    lib/QC_HashListIterator.qpp
    lib/QC_HashListReverseIterator.qpp
    lib/QC_ListHashIterator.qpp
    lib/QC_ListHashReverseIterator.qpp
    lib/QC_AbstractLineIterator.qpp
    lib/QC_FileLineIterator.qpp
    lib/QC_DataLineIterator.qpp
    lib/QC_InputStreamLineIterator.qpp
    lib/QC_SingleValueIterator.qpp
    lib/QC_AbstractDatasource.qpp
    lib/QC_AbstractSQLStatement.qpp
    lib/QC_ColumnarResult.qpp
    lib/QC_RangeIterator.qpp
    lib/QC_StringSplitIterator.qpp
    lib/QC_StringRegexSplitIterator.qpp
    lib/QC_RegexMatchIterator.qpp
    lib/QC_StringCharIterator.qpp
    lib/QC_Scanner.qpp
    lib/QC_Datasource.qpp
    lib/QC_DatasourcePool.qpp
    lib/QC_SqlMutationDeclaration.qpp
    lib/QC_AbstractConnectionPool.qpp
    lib/QC_Dir.qpp
    lib/QC_ReadOnlyFile.qpp
    lib/QC_File.qpp
    lib/QC_FtpClient.qpp
    lib/QC_Gate.qpp
    lib/QC_GetOpt.qpp
    lib/QC_HTTPClient.qpp
    lib/QC_Mutex.qpp
    lib/QC_Program.qpp
    lib/QC_ProgramControl.qpp
    lib/QC_DebugProgram.qpp
    lib/QC_Breakpoint.qpp
    lib/QC_Expression.qpp
    lib/QC_Regex.qpp
    lib/QC_RegexSubst.qpp
    lib/QC_RegexExtract.qpp
    lib/QC_Queue.qpp
    lib/QC_RWLock.qpp
    lib/QC_SandboxManager.qpp
    lib/QC_HostAttestation.qpp
    lib/QC_SQLStatement.qpp
    lib/QC_Sequence.qpp
    lib/QC_Socket.qpp
    lib/QC_TermIOS.qpp
    lib/QC_TimeZone.qpp
    lib/QC_TreeMap.qpp
    lib/QC_QoreParseOptions.qpp
    lib/QC_SSLCertificate.qpp
    lib/QC_SSLPrivateKey.qpp
    lib/QC_SSLTrustStore.qpp
    lib/QC_ThreadPool.qpp
    lib/QC_StreamBase.qpp
    lib/QC_InputStream.qpp
    lib/QC_BinaryInputStream.qpp
    lib/QC_StringInputStream.qpp
    lib/QC_FileInputStream.qpp
    lib/QC_EncodingConversionInputStream.qpp
    lib/QC_OutputStream.qpp
    lib/QC_BinaryOutputStream.qpp
    lib/QC_StringOutputStream.qpp
    lib/QC_FileOutputStream.qpp
    lib/QC_EncodingConversionOutputStream.qpp
    lib/QC_StreamPipe.qpp
    lib/QC_CallContext.qpp
    lib/QC_Digest.qpp
    lib/QC_WebSocketCloseRecord.qpp
    lib/QC_PipeInputStream.qpp
    lib/QC_PipeOutputStream.qpp
    lib/QC_StreamWriter.qpp
    lib/QC_StreamReader.qpp
    lib/QC_BufferedStreamReader.qpp
    lib/QC_Transform.qpp
    lib/QC_TransformInputStream.qpp
    lib/QC_TransformOutputStream.qpp
    lib/QC_StdoutOutputStream.qpp
    lib/QC_StderrOutputStream.qpp
    lib/QC_Serializable.qpp
    lib/QC_SandboxSerializable.qpp
    lib/QC_AbstractPollableIoObject.qpp
    lib/QC_AbstractPollableIoObjectBase.qpp
    lib/QC_SendRateMonitor.qpp
    lib/QC_AbstractPollOperation.qpp
    lib/QC_SocketPollOperationBase.qpp
    lib/QC_SocketPollOperation.qpp
    lib/QC_FilePollOperation.qpp
    lib/QC_DelegatingPollOperation.qpp
    lib/QC_FtpControlPollOperation.qpp
    lib/QC_FtpDataPollOperation.qpp
    lib/QC_AbstractHttpPollConnection.qpp
    lib/QC_HttpClientConnectionBase.qpp
    lib/QC_HttpClientConnectionManagerBase.qpp
    lib/QC_HttpIdlePollOperationBase.qpp
    lib/QC_HttpKeepAlivePollOperationBase.qpp
    lib/QC_FastCell.qpp
    lib/QC_FastResponseSlot.qpp
    lib/QC_HttpFastRoutes.qpp
    lib/QC_HttpAcceptPollOperationBase.qpp
    lib/QC_Http2PollOperationBase.qpp
    lib/QC_HttpWebSocketPollOperationBase.qpp
    lib/QC_WebSocketClientPollOperationBase.qpp
    lib/QC_PollPipeline.qpp
    lib/QC_Http1ClientPollOperationBase.qpp
    lib/QC_Http3ClientPollOperationBase.qpp
    lib/QC_Http3ServerPollOperation.qpp
    lib/QC_HttpClientPingPollOperationBase.qpp
    lib/QC_Http2ClientPollOperationBase.qpp
    lib/QC_HttpClientConnection.qpp
    lib/QC_EventLoop.qpp
    lib/QC_EventNotifier.qpp
    lib/QC_LoggerInterfaceBase.qpp
    lib/QC_AsyncIoController.qpp
    lib/ql_misc.qpp
    lib/ql_websocket.qpp
    lib/ql_compression.qpp
    lib/ql_thread.qpp
    lib/ql_crypto.qpp
    lib/ql_lib.qpp
    lib/ql_file.qpp
    lib/ql_string.qpp
    lib/ql_time.qpp
    lib/ql_math.qpp
    lib/ql_list.qpp
    lib/ql_type.qpp
    lib/ql_pwd.qpp
    lib/ql_object.qpp
    lib/ql_env.qpp
    lib/ql_dbi.qpp
    lib/ql_context.qpp
    lib/qc_option.qpp
    lib/qc_errno.qpp
    lib/qc_qore.qpp
)

set(PSEUDO_QPP_SRC
    lib/Pseudo_QC_All.qpp
    lib/Pseudo_QC_Nothing.qpp
    lib/Pseudo_QC_Date.qpp
    lib/Pseudo_QC_Object.qpp
    lib/Pseudo_QC_Hash.qpp
    lib/Pseudo_QC_String.qpp
    lib/Pseudo_QC_Binary.qpp
    lib/Pseudo_QC_List.qpp
    lib/Pseudo_QC_Buffer.qpp
    lib/Pseudo_QC_Bool.qpp
    lib/Pseudo_QC_Char.qpp
    lib/Pseudo_QC_Int.qpp
    lib/Pseudo_QC_Float.qpp
    lib/Pseudo_QC_Number.qpp
    lib/Pseudo_QC_Closure.qpp
    lib/Pseudo_QC_Callref.qpp
)

set(QORE_BIN_FILES
    doxygen/qdx
    doxygen/qjar
    bin/qdp
    bin/qget
    bin/rest
    bin/qschema
    bin/schema-reverse
    bin/sfrest
    bin/saprest
    bin/sqlutil
    bin/qdbg
    bin/qdbg-server
    bin/qdbg-remote
    bin/qdbg-vsc-adapter
    bin/qdbg-mcp
    bin/qore-i18n
    bin/qore-data-provider-i18n
    bin/qore-openapi3-gen
    bin/qore-asyncapi-gen
    bin/qore-onnx
    bin/qdiff
    bin/qfmt
    bin/qpatch
    bin/qls
    bin/qore-setup-editors
    bin/qore-extract-qm-metadata
)

set(QORE_DOX_TMPL_SRC
    doxygen/lang/mainpage.dox.tmpl
    doxygen/lang/000_intro.dox.tmpl
    doxygen/lang/105_desc_overview.dox.tmpl
    doxygen/lang/110_environment_variables.dox.tmpl
    doxygen/lang/115_conditional_parsing.dox.tmpl
    doxygen/lang/120_modules.dox.tmpl
    doxygen/lang/125_include_files.dox.tmpl
    doxygen/lang/130_identifiers.dox.tmpl
    doxygen/lang/135_comments.dox.tmpl
    doxygen/lang/140_variables.dox.tmpl
    doxygen/lang/145_basic_data_types.dox.tmpl
    doxygen/lang/147_fast_text_processing.dox.tmpl
    doxygen/lang/150_container_data_types.dox.tmpl
    doxygen/lang/152_code_data_types.dox.tmpl
    doxygen/lang/155_data_type_declarations.dox.tmpl
    doxygen/lang/157_lvalue_references.dox.tmpl
    doxygen/lang/160_overloading.dox.tmpl
    doxygen/lang/165_time_zones.dox.tmpl
    doxygen/lang/170_character_encoding.dox.tmpl
    doxygen/lang/172_streams.dox.tmpl
    doxygen/lang/175_expressions.dox.tmpl
    doxygen/lang/180_operators.dox.tmpl
    doxygen/lang/185_qore_regex.dox.tmpl
    doxygen/lang/190_date_time_arithmetic.dox.tmpl
    doxygen/lang/195_statements.dox.tmpl
    doxygen/lang/200_functions.dox.tmpl
    doxygen/lang/202_code_flags.dox.tmpl
    doxygen/lang/205_namespaces.dox.tmpl
    doxygen/lang/210_constants.dox.tmpl
    doxygen/lang/215_classes.dox.tmpl
    doxygen/lang/217_hashdecl.dox.tmpl
    doxygen/lang/218_enums.dox.tmpl
    doxygen/lang/220_threading.dox.tmpl
    doxygen/lang/222_sandboxing.dox.tmpl
    doxygen/lang/223_execution_modes.dox.tmpl
    doxygen/lang/224_plugin_types.dox.tmpl
    doxygen/lang/225_exception_handling.dox.tmpl
    doxygen/lang/226_ai_model_deployment.dox.tmpl
    doxygen/lang/227_http_client_migration.dox.tmpl
    doxygen/lang/228_interruptible_io_module_guide.dox.tmpl
    doxygen/lang/229_debugging.dox.tmpl
    doxygen/lang/230_signal_handling.dox.tmpl
    doxygen/lang/232_tls_verification_migration.dox.tmpl
    doxygen/lang/233_url_parse_modes.dox.tmpl
    doxygen/lang/235_event_handling.dox.tmpl
    doxygen/lang/240_command_line_processing.dox.tmpl
    doxygen/lang/245_parse_directives.dox.tmpl
    doxygen/lang/250_warnings.dox.tmpl
    doxygen/lang/255_keywords.dox.tmpl
    doxygen/lang/258_common_pitfalls.dox.tmpl
    doxygen/lang/900_release_notes.dox.tmpl
    doxygen/lang/901_porting_3_0.dox.tmpl
    doxygen/lang/902_new_features_3_0.dox.tmpl
    doxygen/lang/903_module_changes_3_0.dox.tmpl
    doxygen/lang/904_bug_fixes_3_0.dox.tmpl
)

# qore interpreter
set(QORE_CPP_SRC command-line.cpp qore-main.cpp)
#set(QR_CPP_SRC command-line.cpp qr-main.cpp)

# find needed libraries
qore_find_pthreads()
find_package(ICONV REQUIRED)
# Allow BISON_EXECUTABLE to be set from environment variable
if(NOT BISON_EXECUTABLE AND DEFINED ENV{BISON_EXECUTABLE})
    set(BISON_EXECUTABLE $ENV{BISON_EXECUTABLE} CACHE FILEPATH "Path to bison executable")
endif()
find_package(BISON REQUIRED)
find_package(FLEX 2.5.35 REQUIRED)
# Allow OPENSSL_ROOT_DIR to be set from environment variable (e.g. /etc/profile.d/quic.sh)
if(NOT OPENSSL_ROOT_DIR AND DEFINED ENV{OPENSSL_ROOT_DIR})
    set(OPENSSL_ROOT_DIR $ENV{OPENSSL_ROOT_DIR})
endif()
find_package(OpenSSL REQUIRED)
include("${CMAKE_SOURCE_DIR}/cmake/QoreCheckOpenSslVersion.cmake")
qore_check_openssl_version("${OPENSSL_VERSION}" "${OPENSSL_INCLUDE_DIR}")
find_package(ZLIB REQUIRED)
find_package(MPFR REQUIRED)
# libqore calls GMP directly (qore#6278): it is linked explicitly, not only through libmpfr
find_package(GMP REQUIRED)
find_package(BZip2 REQUIRED)
find_package(LibYAML REQUIRED)

# LLVM configuration for JIT compilation (required)
# On macOS, LLVM is typically not in the default search path (MacPorts installs
# to /opt/local/libexec/llvm-XX/, Homebrew to /opt/homebrew/opt/llvm/).
# Use llvm-config --cmakedir to find the active version (respects port select / brew link).
if(APPLE AND NOT DEFINED LLVM_DIR)
    find_program(LLVM_CONFIG_EXECUTABLE NAMES llvm-config
        PATHS /opt/local/bin /opt/homebrew/bin /usr/local/bin
        NO_DEFAULT_PATH)
    if(LLVM_CONFIG_EXECUTABLE)
        execute_process(
            COMMAND ${LLVM_CONFIG_EXECUTABLE} --cmakedir
            OUTPUT_VARIABLE LLVM_CMAKE_DIR
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(LLVM_CMAKE_DIR)
            set(LLVM_DIR "${LLVM_CMAKE_DIR}" CACHE PATH "LLVM cmake directory")
            message(STATUS "Auto-detected LLVM cmake dir via llvm-config: ${LLVM_DIR}")
        endif()
    endif()
endif()
if (DEFINED CMAKE_DISABLE_FIND_PACKAGE_LibEdit)
    set(_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT_DEFINED TRUE)
    set(_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT "${CMAKE_DISABLE_FIND_PACKAGE_LibEdit}")
else()
    set(_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT_DEFINED FALSE)
endif()
set(CMAKE_DISABLE_FIND_PACKAGE_LibEdit ON CACHE BOOL "Disable optional LibEdit discovery while loading LLVMConfig" FORCE)
find_package(LLVM REQUIRED CONFIG)
if (_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT_DEFINED)
    set(CMAKE_DISABLE_FIND_PACKAGE_LibEdit "${_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT}" CACHE BOOL "" FORCE)
else()
    unset(CMAKE_DISABLE_FIND_PACKAGE_LibEdit CACHE)
    unset(CMAKE_DISABLE_FIND_PACKAGE_LibEdit)
endif()
unset(_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT_DEFINED)
unset(_QORE_SAVE_CMAKE_DISABLE_FIND_PACKAGE_LIBEDIT)
message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
message(STATUS "LLVM_INCLUDE_DIRS=${LLVM_INCLUDE_DIRS}")

# Homebrew LLVM loads zstd before Arrow, but can leave the zstd export set
# without the aggregate target that a later Arrow find_dependency(zstd) expects.
if (TARGET zstd::libzstd_shared AND NOT TARGET zstd::libzstd)
    add_library(zstd::libzstd INTERFACE IMPORTED)
    set_property(TARGET zstd::libzstd PROPERTY
        INTERFACE_LINK_LIBRARIES zstd::libzstd_shared)
elseif (TARGET zstd::libzstd_static AND NOT TARGET zstd::libzstd)
    add_library(zstd::libzstd INTERFACE IMPORTED)
    set_property(TARGET zstd::libzstd PROPERTY
        INTERFACE_LINK_LIBRARIES zstd::libzstd_static)
endif()

# LLVM libraries - find_package(LLVM CONFIG) sets LLVM_LIBRARY_DIRS
# but not LLVM_LIBRARIES, so we need to find the main LLVM library ourselves.
# On Debian/Ubuntu, prefer the multiarch runtime library symlink
# (/usr/lib/<multiarch>/libLLVM-<major>.so) over the development package path
# (/usr/lib/llvm-<major>/lib/libLLVM.so) to avoid leaking the development
# directory into installed RUNPATHs and confusing dpkg-shlibdeps.
string(REGEX MATCH "^[0-9]+" QORE_LLVM_MAJOR_VERSION "${LLVM_PACKAGE_VERSION}")
# find_library() below caches QORE_LLVM_SYSTEM_LIBRARY / LLVM_LIBRARIES and will
# not re-search once they are set.  When LLVM_DIR is repointed at a different
# LLVM in an existing build tree (e.g. switching llvm-20 -> llvm-21), the cached
# library would stay pinned to the previous version, silently mixing the new
# headers with the old runtime library (an ABI mismatch).  Invalidate the cached
# results whenever the resolved LLVM (cmake dir + version) differs from what they
# were last resolved for, so find_library re-runs.
set(_qore_llvm_lib_fingerprint "${LLVM_DIR}|${LLVM_PACKAGE_VERSION}")
if(DEFINED QORE_LLVM_LIBRARY_FINGERPRINT AND
        NOT QORE_LLVM_LIBRARY_FINGERPRINT STREQUAL "${_qore_llvm_lib_fingerprint}")
    unset(QORE_LLVM_SYSTEM_LIBRARY CACHE)
    unset(LLVM_LIBRARIES CACHE)
    unset(QORE_LLVM_HAVE_UNCONDBRINST CACHE)
endif()
set(QORE_LLVM_LIBRARY_FINGERPRINT "${_qore_llvm_lib_fingerprint}"
    CACHE INTERNAL "LLVM dir+version the cached LLVM library was resolved for")
set(QORE_LLVM_LIBRARY_NAMES)
if(QORE_LLVM_MAJOR_VERSION)
    list(APPEND QORE_LLVM_LIBRARY_NAMES LLVM-${QORE_LLVM_MAJOR_VERSION})
endif()
list(APPEND QORE_LLVM_LIBRARY_NAMES LLVM)
if(UNIX AND NOT APPLE)
    set(QORE_LLVM_SYSTEM_LIBRARY_PATHS)
    if(CMAKE_LIBRARY_ARCHITECTURE)
        list(APPEND QORE_LLVM_SYSTEM_LIBRARY_PATHS "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
    endif()
    list(APPEND QORE_LLVM_SYSTEM_LIBRARY_PATHS "/usr/lib" "/usr/lib64")
    find_library(QORE_LLVM_SYSTEM_LIBRARY NAMES ${QORE_LLVM_LIBRARY_NAMES}
        PATHS ${QORE_LLVM_SYSTEM_LIBRARY_PATHS} NO_DEFAULT_PATH)
    if(QORE_LLVM_SYSTEM_LIBRARY AND LLVM_DIR MATCHES "^/usr/lib/llvm-[0-9]+/cmake$")
        set(LLVM_LIBRARIES "${QORE_LLVM_SYSTEM_LIBRARY}" CACHE FILEPATH "LLVM library" FORCE)
        message(STATUS "Found LLVM library: ${LLVM_LIBRARIES}")
    endif()
endif()
if(NOT LLVM_LIBRARIES AND LLVM_LIBRARY_DIRS)
    # Try to find the unified LLVM library in the provided directory
    find_library(LLVM_LIBRARIES NAMES ${QORE_LLVM_LIBRARY_NAMES} HINTS ${LLVM_LIBRARY_DIRS} NO_DEFAULT_PATH)
    if(LLVM_LIBRARIES)
        message(STATUS "Found LLVM library: ${LLVM_LIBRARIES}")
    else()
        message(WARNING "Could not find LLVM library in ${LLVM_LIBRARY_DIRS}, searching standard paths...")
        find_library(LLVM_LIBRARIES NAMES ${QORE_LLVM_LIBRARY_NAMES})
        if(LLVM_LIBRARIES)
            message(STATUS "Found LLVM library (standard path): ${LLVM_LIBRARIES}")
        else()
            message(FATAL_ERROR "Could not find LLVM library")
        endif()
    endif()
endif()

set(LLVM_LIBS ${LLVM_LIBRARIES})
message(STATUS "LLVM_LIBS=${LLVM_LIBS}")
message(STATUS "LLVM library directory: ${LLVM_LIBRARY_DIR}")

find_package(PkgConfig REQUIRED)
pkg_check_modules(PCRE2 REQUIRED libpcre2-8)

# ICU is required so the bundled i18n module is always built and available.
pkg_check_modules(ICU QUIET icu-uc icu-i18n)
if(ICU_FOUND)
    if(ICU_VERSION)
        message(STATUS "Found ICU: ${ICU_VERSION}")
    else()
        message(STATUS "Found ICU")
    endif()
else()
    find_package(ICU COMPONENTS uc i18n REQUIRED)
endif()

# c-ares is required for asynchronous DNS resolution in socket I/O.
# Prefer an adequate system install; fall back to building the latest stable
# release from source via FetchContent (statically linked) when the system
# package is missing or older than the minimum.
#
# Require 1.34.9 for its DNS security fixes (the 1.34.7 fixes for CVE-2026-33630,
# CVE-2026-69184 and CVE-2026-69186, and the use-after-free and cache fixes of
# 1.34.9), the 1.34.8 callback API compatibility fix and the lost-query fix
# that Qore patched into 1.34.7 and 1.34.8. Apply the same minimum to system
# libraries and the source fallback: updating only the fallback leaves older
# system resolvers in use.
#
# IMPORTANT: consume the pkg-config IMPORTED_TARGET (PkgConfig::CARES_PKG),
# NOT the bare ${CARES_PKG_LIBRARIES} name, so the linker resolves the exact
# library pkg-config reports (full path + include dirs) rather than a
# different libcares earlier in its default search path.
# minimum supported version and the version of the source fallback
qore_third_party_version(c-ares CARES_VERSION)
set(CARES_FOUND_SYSTEM FALSE)
pkg_check_modules(CARES_PKG QUIET IMPORTED_TARGET "libcares>=${CARES_VERSION}")
if (CARES_PKG_FOUND)
    message(STATUS "Found system c-ares: ${CARES_PKG_VERSION}")
    list(APPEND LIBQORE_OPTIONAL_LIBS PkgConfig::CARES_PKG)
    set(CARES_FOUND_SYSTEM TRUE)
else()
    # Try to find c-ares without pkg-config, applying the same version gate.
    # find_library returns a full path (not a bare name).
    find_path(CARES_INCLUDE_DIR ares.h)
    find_library(CARES_LIBRARY NAMES cares)
    if (CARES_INCLUDE_DIR AND CARES_LIBRARY
            AND EXISTS "${CARES_INCLUDE_DIR}/ares_version.h")
        file(STRINGS "${CARES_INCLUDE_DIR}/ares_version.h" _cares_ver_str
             REGEX "^#define ARES_VERSION_STR ")
        if (_cares_ver_str MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
            set(_cares_ver "${CMAKE_MATCH_1}")
            if (_cares_ver VERSION_LESS CARES_VERSION)
                message(STATUS "system c-ares ${_cares_ver} too old (need >= ${CARES_VERSION}); will build from source")
            else()
                message(STATUS "Found system c-ares: ${CARES_LIBRARY} (${_cares_ver})")
                list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${CARES_INCLUDE_DIR})
                list(APPEND LIBQORE_OPTIONAL_LIBS ${CARES_LIBRARY})
                set(CARES_FOUND_SYSTEM TRUE)
            endif()
        endif()
    endif()
endif()

if (NOT CARES_FOUND_SYSTEM)
    if (QORE_REQUIRE_SYSTEM_DEPENDENCIES)
        message(FATAL_ERROR "System c-ares >= ${CARES_VERSION} is required; dependency downloads are disabled")
    endif()
    # Build the latest stable c-ares from source via FetchContent.
    message(STATUS "system c-ares not found or too old; building from source (c-ares ${CARES_VERSION})")
    include(FetchContent)

    # Save cache variables we override for the subproject build
    set(_SAVE_CARES_BUILD_TESTING ${BUILD_TESTING})
    set(_SAVE_CARES_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
    set(_SAVE_CARES_STATIC ${CARES_STATIC})
    set(_SAVE_CARES_SHARED ${CARES_SHARED})
    set(_SAVE_CARES_INSTALL ${CARES_INSTALL})
    set(_SAVE_CARES_STATIC_PIC ${CARES_STATIC_PIC})
    set(_SAVE_CARES_BUILD_TOOLS ${CARES_BUILD_TOOLS})
    set(_SAVE_CARES_PIC ${CMAKE_POSITION_INDEPENDENT_CODE})

    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(CARES_STATIC ON CACHE BOOL "" FORCE)
    set(CARES_SHARED OFF CACHE BOOL "" FORCE)
    set(CARES_INSTALL OFF CACHE BOOL "" FORCE)
    set(CARES_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    # Static lib linked into libqore.so needs -fPIC
    set(CARES_STATIC_PIC ON CACHE BOOL "" FORCE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "" FORCE)

    qore_third_party_source_args(c-ares _qore_cares_source)
    FetchContent_Declare(cares
        ${_qore_cares_source}
        ${QORE_FETCHCONTENT_URL_OPTIONS}
        # Open every file in bundled c-ares with O_CLOEXEC on POSIX (qore#9120)
        PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/PatchCaresCloexec.cmake
        EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(cares)
    # GCC 13 (aarch64) reports a memcpy() into an address union in a Release build
    qore_third_party_disable_warnings("${cares_SOURCE_DIR}" GCC_WARNINGS stringop-overflow)

    # Restore cache variables
    if (DEFINED _SAVE_CARES_BUILD_TESTING)
        set(BUILD_TESTING ${_SAVE_CARES_BUILD_TESTING} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_TESTING CACHE)
    endif()
    if (DEFINED _SAVE_CARES_BUILD_SHARED_LIBS)
        set(BUILD_SHARED_LIBS ${_SAVE_CARES_BUILD_SHARED_LIBS} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_SHARED_LIBS CACHE)
    endif()
    if (DEFINED _SAVE_CARES_STATIC)
        set(CARES_STATIC ${_SAVE_CARES_STATIC} CACHE BOOL "" FORCE)
    else()
        unset(CARES_STATIC CACHE)
    endif()
    if (DEFINED _SAVE_CARES_SHARED)
        set(CARES_SHARED ${_SAVE_CARES_SHARED} CACHE BOOL "" FORCE)
    else()
        unset(CARES_SHARED CACHE)
    endif()
    if (DEFINED _SAVE_CARES_INSTALL)
        set(CARES_INSTALL ${_SAVE_CARES_INSTALL} CACHE BOOL "" FORCE)
    else()
        unset(CARES_INSTALL CACHE)
    endif()
    if (DEFINED _SAVE_CARES_STATIC_PIC)
        set(CARES_STATIC_PIC ${_SAVE_CARES_STATIC_PIC} CACHE BOOL "" FORCE)
    else()
        unset(CARES_STATIC_PIC CACHE)
    endif()
    if (DEFINED _SAVE_CARES_BUILD_TOOLS)
        set(CARES_BUILD_TOOLS ${_SAVE_CARES_BUILD_TOOLS} CACHE BOOL "" FORCE)
    else()
        unset(CARES_BUILD_TOOLS CACHE)
    endif()
    if (DEFINED _SAVE_CARES_PIC)
        set(CMAKE_POSITION_INDEPENDENT_CODE ${_SAVE_CARES_PIC} CACHE BOOL "" FORCE)
    else()
        unset(CMAKE_POSITION_INDEPENDENT_CODE CACHE)
    endif()

    # The c-ares::cares alias resolves to the static target (CARES_SHARED=OFF)
    # and carries its own INTERFACE include directories.
    list(APPEND LIBQORE_OPTIONAL_LIBS c-ares::cares)
endif()
set(HAVE_CARES TRUE)

# Kerberos 5 / GSSAPI support is required.  Prefer pkg-config where it is
# available, then fall back to krb5-config and finally direct header/library
# lookup for platforms without pkg-config metadata.
set(QORE_KRB5_FOUND FALSE)
pkg_check_modules(KRB5 QUIET krb5)
pkg_check_modules(GSSAPI QUIET krb5-gssapi)
if (KRB5_FOUND AND GSSAPI_FOUND)
    set(QORE_KRB5_FOUND TRUE)
    set(QORE_KRB5_INCLUDE_DIRS ${KRB5_INCLUDE_DIRS} ${GSSAPI_INCLUDE_DIRS})
    set(QORE_KRB5_LIBRARY_DIRS ${KRB5_LIBRARY_DIRS} ${GSSAPI_LIBRARY_DIRS})
    set(QORE_KRB5_LINK_LIBRARIES ${GSSAPI_LDFLAGS} ${KRB5_LDFLAGS})
    set(QORE_KRB5_VERSION "${KRB5_VERSION}")
else()
    find_program(KRB5_CONFIG_EXECUTABLE NAMES krb5-config)
    if (KRB5_CONFIG_EXECUTABLE)
        execute_process(
            COMMAND ${KRB5_CONFIG_EXECUTABLE} --cflags
            OUTPUT_VARIABLE _krb5_config_cflags
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _krb5_config_cflags_result
        )
        execute_process(
            COMMAND ${KRB5_CONFIG_EXECUTABLE} --libs gssapi
            OUTPUT_VARIABLE _krb5_config_libs
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _krb5_config_libs_result
        )
        if (_krb5_config_cflags_result EQUAL 0 AND _krb5_config_libs_result EQUAL 0)
            separate_arguments(_krb5_config_cflags_list UNIX_COMMAND "${_krb5_config_cflags}")
            separate_arguments(_krb5_config_libs_list UNIX_COMMAND "${_krb5_config_libs}")
            foreach(_krb5_config_flag ${_krb5_config_cflags_list})
                if (_krb5_config_flag MATCHES "^-I(.+)")
                    list(APPEND QORE_KRB5_INCLUDE_DIRS "${CMAKE_MATCH_1}")
                else()
                    list(APPEND QORE_KRB5_CFLAGS "${_krb5_config_flag}")
                endif()
            endforeach()
            set(QORE_KRB5_LINK_LIBRARIES ${_krb5_config_libs_list})
            set(QORE_KRB5_FOUND TRUE)
        endif()
    endif()
endif()
if (NOT QORE_KRB5_FOUND)
    find_path(QORE_KRB5_INCLUDE_DIR krb5.h)
    find_path(QORE_GSSAPI_INCLUDE_DIR gssapi/gssapi.h)
    find_library(QORE_KRB5_LIBRARY NAMES krb5 Kerberos)
    find_library(QORE_GSSAPI_LIBRARY NAMES gssapi_krb5 gssapi GSS)
    if (QORE_KRB5_INCLUDE_DIR AND QORE_GSSAPI_INCLUDE_DIR
            AND QORE_KRB5_LIBRARY AND QORE_GSSAPI_LIBRARY)
        set(QORE_KRB5_INCLUDE_DIRS ${QORE_KRB5_INCLUDE_DIR} ${QORE_GSSAPI_INCLUDE_DIR})
        set(QORE_KRB5_LINK_LIBRARIES ${QORE_GSSAPI_LIBRARY} ${QORE_KRB5_LIBRARY})
        set(QORE_KRB5_FOUND TRUE)
    endif()
endif()
if (QORE_KRB5_INCLUDE_DIRS)
    list(REMOVE_DUPLICATES QORE_KRB5_INCLUDE_DIRS)
endif()
if (QORE_KRB5_LIBRARY_DIRS)
    list(REMOVE_DUPLICATES QORE_KRB5_LIBRARY_DIRS)
endif()
if (QORE_KRB5_LINK_LIBRARIES)
    list(REMOVE_DUPLICATES QORE_KRB5_LINK_LIBRARIES)
endif()
if (NOT QORE_KRB5_FOUND)
    message(FATAL_ERROR
        "Kerberos 5 / GSSAPI development files are required to build Qore. "
        "Install krb5-devel (RHEL/Fedora), libkrb5-dev (Debian/Ubuntu), "
        "krb5-dev (Alpine), or krb5 from MacPorts/Homebrew on macOS.")
endif()

set(CMAKE_REQUIRED_INCLUDES ${QORE_KRB5_INCLUDE_DIRS})
string(REPLACE ";" " " QORE_KRB5_CFLAGS_STRING "${QORE_KRB5_CFLAGS}")
set(CMAKE_REQUIRED_FLAGS ${QORE_KRB5_CFLAGS_STRING})
include(CheckIncludeFile)
check_include_file(krb5.h QORE_HAVE_KRB5_H)
check_include_file(gssapi/gssapi.h QORE_HAVE_GSSAPI_H)
check_include_file(gssapi/gssapi_ext.h QORE_HAVE_GSSAPI_EXT_H)
check_include_file(gssapi/gssapi_krb5.h QORE_HAVE_GSSAPI_KRB5_H)
unset(CMAKE_REQUIRED_INCLUDES)
unset(CMAKE_REQUIRED_FLAGS)
if (NOT QORE_HAVE_KRB5_H OR NOT QORE_HAVE_GSSAPI_H
        OR NOT QORE_HAVE_GSSAPI_EXT_H OR NOT QORE_HAVE_GSSAPI_KRB5_H)
    message(FATAL_ERROR
        "Kerberos 5 / GSSAPI headers are incomplete; krb5.h, "
        "gssapi/gssapi.h, gssapi/gssapi_ext.h, and "
        "gssapi/gssapi_krb5.h are required")
endif()

message(STATUS "Found Kerberos 5 / GSSAPI: ${QORE_KRB5_LINK_LIBRARIES}")

# Required compression libraries
# Brotli (required)
pkg_check_modules(BROTLI_ENC QUIET libbrotlienc)
pkg_check_modules(BROTLI_DEC QUIET libbrotlidec)
if(BROTLI_ENC_FOUND AND BROTLI_DEC_FOUND)
    message(STATUS "Found Brotli: ${BROTLI_ENC_VERSION}")
    # link the full paths that pkg-config's library directories resolve to (as for zstd below): the bare names in
    # BROTLI_*_LIBRARIES only resolve when the library is on the linker's default search path, which Homebrew's
    # /opt/homebrew on Apple Silicon is not
    list(APPEND LIBQORE_OPTIONAL_LIBS ${BROTLI_ENC_LINK_LIBRARIES} ${BROTLI_DEC_LINK_LIBRARIES})
    list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${BROTLI_ENC_INCLUDE_DIRS})
else()
    # Try to find Brotli without pkg-config
    find_path(BROTLI_INCLUDE_DIR brotli/encode.h)
    find_library(BROTLI_ENC_LIBRARY NAMES brotlienc)
    find_library(BROTLI_DEC_LIBRARY NAMES brotlidec)
    if(BROTLI_INCLUDE_DIR AND BROTLI_ENC_LIBRARY AND BROTLI_DEC_LIBRARY)
        message(STATUS "Found Brotli: ${BROTLI_ENC_LIBRARY}")
        list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${BROTLI_INCLUDE_DIR})
        list(APPEND LIBQORE_OPTIONAL_LIBS ${BROTLI_ENC_LIBRARY} ${BROTLI_DEC_LIBRARY})
    else()
        message(FATAL_ERROR "Brotli is required for compression support. Please install libbrotli-dev (Debian/Ubuntu) or brotli-devel (Fedora/RHEL)")
    endif()
endif()
# Always defined since brotli is now required
set(HAVE_BROTLI TRUE)

# Zstandard (required)
pkg_check_modules(ZSTD QUIET libzstd)
if(ZSTD_FOUND)
    # pkg-config reports bare library names (e.g. "zstd") and keeps the search
    # path in ZSTD_LIBRARY_DIRS.  Resolve to an absolute path: targets that link
    # zstd on their own (qcc) and the AOT static link recipe carry no -L of their
    # own, so a bare -lzstd only resolves when the library happens to live on the
    # default linker search path (it does not under /opt/local or /opt/homebrew).
    # search the pkg-config dir first and exclusively, so the library matches the
    # headers pkg-config reported when several prefixes are installed
    # (MacPorts + Homebrew); fall back to the default search path otherwise
    if(ZSTD_LIBRARY_DIRS)
        find_library(ZSTD_LIBRARY NAMES ${ZSTD_LIBRARIES} zstd
            PATHS ${ZSTD_LIBRARY_DIRS} NO_DEFAULT_PATH)
    endif()
    find_library(ZSTD_LIBRARY NAMES ${ZSTD_LIBRARIES} zstd)
    if(ZSTD_LIBRARY)
        message(STATUS "Found Zstandard: ${ZSTD_LIBRARY} (${ZSTD_VERSION})")
        list(APPEND LIBQORE_OPTIONAL_LIBS ${ZSTD_LIBRARY})
    else()
        message(STATUS "Found Zstandard: ${ZSTD_VERSION}")
        list(APPEND LIBQORE_OPTIONAL_LIBS ${ZSTD_LIBRARIES})
        # keep the bare names resolvable for every target defined below
        link_directories(${ZSTD_LIBRARY_DIRS})
    endif()
    list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${ZSTD_INCLUDE_DIRS})
else()
    # Try to find Zstd without pkg-config
    find_path(ZSTD_INCLUDE_DIR zstd.h)
    find_library(ZSTD_LIBRARY NAMES zstd)
    if(ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
        message(STATUS "Found Zstandard: ${ZSTD_LIBRARY}")
        list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${ZSTD_INCLUDE_DIR})
        list(APPEND LIBQORE_OPTIONAL_LIBS ${ZSTD_LIBRARY})
    else()
        message(FATAL_ERROR "Zstandard is required for compression support. Please install libzstd-dev (Debian/Ubuntu) or libzstd-devel (Fedora/RHEL)")
    endif()
endif()
# canonical zstd link spec for targets that link zstd directly (qcc); prefers the
# absolute path so no -L from an unrelated package is needed on the link line
if(ZSTD_LIBRARY)
    set(QORE_ZSTD_LIBS ${ZSTD_LIBRARY})
else()
    set(QORE_ZSTD_LIBS ${ZSTD_LIBRARIES})
endif()
# Always defined since zstd is now required
set(HAVE_ZSTD TRUE)

# LZ4 (required)
pkg_check_modules(LZ4 QUIET liblz4)
if(LZ4_FOUND)
    message(STATUS "Found LZ4: ${LZ4_VERSION}")
    # full paths, as for Brotli above
    list(APPEND LIBQORE_OPTIONAL_LIBS ${LZ4_LINK_LIBRARIES})
    list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${LZ4_INCLUDE_DIRS})
else()
    # Try to find LZ4 without pkg-config
    find_path(LZ4_INCLUDE_DIR lz4.h)
    find_library(LZ4_LIBRARY NAMES lz4)
    if(LZ4_INCLUDE_DIR AND LZ4_LIBRARY)
        message(STATUS "Found LZ4: ${LZ4_LIBRARY}")
        list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${LZ4_INCLUDE_DIR})
        list(APPEND LIBQORE_OPTIONAL_LIBS ${LZ4_LIBRARY})
    else()
        message(FATAL_ERROR "LZ4 is required for compression support. Please install liblz4-dev (Debian/Ubuntu) or lz4-devel (Fedora/RHEL)")
    endif()
endif()
# Always defined since lz4 is now required
set(HAVE_LZ4 TRUE)

# musl's allocator (mallocng) releases freed memory to the kernel almost immediately, so allocation-heavy
# workloads - above all LLVM, which every AOT compilation runs - spend most of their time in mmap/munmap/madvise
# and page faults instead of in user code; an AOT batch that takes 12s with glibc takes 60s on musl, 165s of it
# in the kernel.  jemalloc restores parity (11s, 0.6s system time) at the same peak RSS, so every musl build of
# libqore links it in statically.
#
# it has to be linked into libqore itself and not just added as a DT_NEEDED dependency: musl resolves symbols
# breadth-first, so libc is reached before any second-level dependency of libqore and keeps ownership of malloc.
# libqore precedes libc in the DT_NEEDED list of every binary that links it, so when libqore defines malloc, that
# definition is the one the whole process uses.
OPTION(QORE_DISABLE_JEMALLOC "do not link jemalloc into libqore on musl targets" OFF)
set(QORE_MUSL FALSE)
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} -dumpmachine
        OUTPUT_VARIABLE QORE_TARGET_TRIPLE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if (QORE_TARGET_TRIPLE MATCHES "musl")
        set(QORE_MUSL TRUE)
    endif()
endif()

# The thread-local variables of libqore are accessed through TLS descriptors on x86_64 Linux (issue #7006).  libqore
# is a shared library that is also loaded with dlopen() (the Python module loads it so), so it cannot use the
# initial-exec TLS model; with the general-dynamic model of -fPIC, every access of a thread-local variable called
# __tls_get_addr(), about 5% of the instructions of code that runs mostly in the library (AOT-compiled modules).  A
# TLS descriptor (-mtls-dialect=gnu2, the default on aarch64) resolves to a few instructions when the library's TLS
# block is in the static TLS area, as it is when the library is linked, and keeps working when it is loaded with
# dlopen().  glibc and musl support them on x86_64; only Linux is enabled, as the other ELF systems (FreeBSD and the
# like) are not tested with them.  It is a target option, not part of CMAKE_CXX_FLAGS, so it does not change the AOT
# identity (qcc-format-config.txt).  It is decided here, before the jemalloc build below, which is compiled with it
# too: jemalloc's thread-specific data (je_tsd_tls), accessed by every malloc() and free(), is linked into libqore,
# and would otherwise keep the general-dynamic model.  get_qore_library_info() reports it (TlsDescriptors).  The LLVM
# libraries linked into libqore are taken as the distribution built them; a general-dynamic thread-local variable in
# them would keep an R_X86_64_DTPMOD64 relocation in libqore, which qore/misc/tls-descriptors.qtest reports.
option(QORE_TLS_DESCRIPTORS "access libqore's thread-local variables through TLS descriptors on x86_64 Linux" ON)
set(QORE_TLS_DESCRIPTORS_USED FALSE)
if (QORE_TLS_DESCRIPTORS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang"
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-mtls-dialect=gnu2 QORE_HAVE_TLS_DIALECT_GNU2)
    if (QORE_HAVE_TLS_DIALECT_GNU2)
        set(QORE_TLS_DESCRIPTORS_USED TRUE)
    endif()
endif()
if (QORE_TLS_DESCRIPTORS_USED)
    set(QORE_LIB_TLS_DESCRIPTORS_VALUE 1)
else()
    set(QORE_LIB_TLS_DESCRIPTORS_VALUE 0)
endif()

set(QORE_JEMALLOC_LIBRARY)
if (QORE_MUSL AND NOT QORE_DISABLE_JEMALLOC)
    if (QORE_REQUIRE_SYSTEM_DEPENDENCIES)
        message(FATAL_ERROR "Bundled jemalloc is disabled by QORE_REQUIRE_SYSTEM_DEPENDENCIES; use QORE_DISABLE_JEMALLOC=ON on musl targets")
    endif()
    # jemalloc is built from source rather than taken from the distribution, because it has to be built with
    # --disable-initial-exec-tls.  Distribution packages compile jemalloc's thread-specific data (je_tsd_tls) with
    # the initial-exec TLS model; linking that archive into libqore.so propagates an R_X86_64_TPOFF64 relocation
    # into the library, and musl's dynamic linker refuses initial-exec TLS relocations in any object loaded with
    # dlopen() ("initial-exec TLS resolves to dynamic definition").  libqore *is* dlopen()ed - that is how the
    # Python module loads it, so a single such relocation makes "import qoreloader" fail outright and takes every
    # embedded-Python user of Qore with it.  glibc absorbs this in its static TLS surplus; musl has no equivalent,
    # so the model has to be ours to choose and not the distribution's.
    #
    # No --with-jemalloc-prefix: libqore must export the allocator under the standard names (see the whole-archive
    # link below), so malloc/free/realloc/... have to stay unprefixed.
    #
    # --disable-cxx, for the same dlopen() reason: jemalloc's C++ integration defines operator new/delete, and
    # those are the one part of the allocator that libqore can win when it is dlopen()ed instead of linked.  libc
    # defines malloc/free and is always loaded before a dlopen()ed libqore, so musl keeps ownership of them; but
    # no libc defines the C++ operators, so they resolve to the first object that does - the jemalloc inside
    # libqore.  jemalloc's operators call je_malloc directly rather than going through the malloc symbol, so the
    # process ends up allocating through jemalloc and freeing through musl, and the first free() of a
    # new()ed pointer faults in musl's get_meta().  Without the operators, new/delete come from libstdc++, which
    # is a plain wrapper around malloc/free and therefore always follows whichever allocator won: jemalloc when
    # libqore is linked (the qore binary keeps the performance win intact), musl when it is dlopen()ed.  Either
    # way the process has exactly one allocator, which is the only property that matters here.
    include(ExternalProject)
    set(QORE_JEMALLOC_PREFIX ${CMAKE_BINARY_DIR}/jemalloc)
    set(QORE_JEMALLOC_STATIC_LIBRARY ${QORE_JEMALLOC_PREFIX}/lib/libjemalloc_pic.a)
    # The source is the pinned jemalloc archive of cmake/third-party-sources.cmake.  QORE_JEMALLOC_URL may name a
    # local path or URL of the same archive instead (e.g. a tarball vendored into a CI image) to avoid a network fetch
    # at build time; the pinned SHA-256 is verified either way, so an override cannot substitute a different tree.
    # Existing build directories cached the upstream URL as the default; it is not an override.
    if (QORE_JEMALLOC_URL MATCHES "^https://github[.]com/jemalloc/jemalloc/releases/download/")
        unset(QORE_JEMALLOC_URL CACHE)
    endif()
    set(QORE_JEMALLOC_URL "" CACHE STRING
        "Local path or URL of the pinned jemalloc source archive, instead of the mirror or upstream source")
    qore_third_party_source_args(jemalloc _qore_jemalloc_source OVERRIDE "${QORE_JEMALLOC_URL}")
    # jemalloc's thread-specific data is accessed as libqore's own thread-local variables are (QORE_TLS_DESCRIPTORS
    # above); EXTRA_CFLAGS is appended to jemalloc's own flags (CFLAGS would replace its optimization flags)
    set(_qore_jemalloc_extra_cflags)
    if (QORE_TLS_DESCRIPTORS_USED)
        set(_qore_jemalloc_extra_cflags "EXTRA_CFLAGS=-mtls-dialect=gnu2")
    endif()
    # jemalloc is built with make, whatever the generator.  The Makefile generators expand $(MAKE), which shares their
    # jobserver; any other generator (Ninja) writes it into its build file literally, which Ninja rejects ("bad
    # $-escape"), so the make program is looked up and given the number of jobs instead (qore#9058)
    if (CMAKE_GENERATOR MATCHES "Makefiles")
        set(_qore_jemalloc_make "$(MAKE)")
    else()
        find_program(QORE_JEMALLOC_MAKE NAMES gmake make)
        if (NOT QORE_JEMALLOC_MAKE)
            message(FATAL_ERROR "make is required to build jemalloc from source with the ${CMAKE_GENERATOR} generator; "
                "install it, set QORE_JEMALLOC_MAKE to it, or use QORE_DISABLE_JEMALLOC=ON")
        endif()
        # the jobs that CMAKE_BUILD_PARALLEL_LEVEL names at configure time, so that the make does not exceed a job
        # budget; otherwise one per logical core
        if (DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL} AND "$ENV{CMAKE_BUILD_PARALLEL_LEVEL}" MATCHES "^[1-9][0-9]*$")
            set(_qore_jemalloc_jobs $ENV{CMAKE_BUILD_PARALLEL_LEVEL})
        else()
            cmake_host_system_information(RESULT _qore_jemalloc_jobs QUERY NUMBER_OF_LOGICAL_CORES)
        endif()
        # never -j0 (the core count can be unavailable)
        if (NOT _qore_jemalloc_jobs OR _qore_jemalloc_jobs LESS 1)
            set(_qore_jemalloc_jobs 1)
        endif()
        set(_qore_jemalloc_make ${QORE_JEMALLOC_MAKE} -j${_qore_jemalloc_jobs})
    endif()
    ExternalProject_Add(jemalloc_ext
        ${_qore_jemalloc_source}
        ${QORE_FETCHCONTENT_URL_OPTIONS}
        PREFIX ${QORE_JEMALLOC_PREFIX}
        CONFIGURE_COMMAND <SOURCE_DIR>/configure
            --prefix=${QORE_JEMALLOC_PREFIX}
            --disable-initial-exec-tls
            --disable-cxx
            # musl exposes sbrk(), but rejects every nonzero increment; use mmap exclusively.
            --disable-dss
            # jemalloc keeps the address space of the memory that it has released (opt.retain, on by default on
            # 64-bit Linux) and never returns it to the kernel: the address space of the buffers that failed reads had
            # grown stayed reserved, and in a process whose address space is limited the failed reads left none for
            # the next allocation (qore#9058); with retain:false the memory is unmapped once it has decayed
            --with-malloc-conf=retain:false
            --disable-shared
            --enable-static
            "CC=${CMAKE_C_COMPILER}"
            ${_qore_jemalloc_extra_cflags}
        # BUILD_BYPRODUCTS names the installed archive, which libqore links, so it is installed by the build step: a
        # generator that restats the byproducts after the build step (Ninja) would otherwise find it unchanged when
        # only the install step writes it, and would relink libqore only in the next build (qore#9058).  The install
        # targets depend on the archive, so one make invocation builds, then installs.  INSTALL_BYPRODUCTS needs
        # CMake 3.26, and the minimum version is 3.14.
        BUILD_COMMAND ${CMAKE_COMMAND} -E env ${_qore_jemalloc_make}
            build_lib_static install_lib_static install_include
        INSTALL_COMMAND ""
        BUILD_BYPRODUCTS ${QORE_JEMALLOC_STATIC_LIBRARY}
    )
    message(STATUS "Building jemalloc from source for musl target (--disable-initial-exec-tls --disable-cxx): "
        "${QORE_JEMALLOC_STATIC_LIBRARY}")
    # the PIC archive is the only one that can be linked into a shared library
    set(QORE_JEMALLOC_LIBRARY ${QORE_JEMALLOC_STATIC_LIBRARY})
endif()

if (NOT (WIN32 OR MINGW OR MSYS))
    find_package(Backtrace)
    if (Backtrace_FOUND)
        list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${Backtrace_INCLUDE_DIRS})
        list(APPEND LIBQORE_OPTIONAL_LIBS ${Backtrace_LIBRARIES})
    endif (Backtrace_FOUND)
endif (NOT (WIN32 OR MINGW OR MSYS))

# io_uring - async file I/O (Linux only, optional)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    pkg_check_modules(URING QUIET liburing>=2.0)
    if(URING_FOUND)
        message(STATUS "Found liburing: ${URING_VERSION}")
        list(APPEND LIBQORE_OPTIONAL_LIBS ${URING_LIBRARIES})
        list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${URING_INCLUDE_DIRS})
        set(HAVE_IO_URING TRUE)
    else()
        # Try to find liburing without pkg-config
        find_path(URING_INCLUDE_DIR liburing.h)
        find_library(URING_LIBRARY NAMES uring)
        if(URING_INCLUDE_DIR AND URING_LIBRARY)
            # Verify the library has the APIs we need (io_uring_prep_cancel64
            # was added in liburing 2.0)
            include(CheckSymbolExists)
            set(CMAKE_REQUIRED_INCLUDES ${URING_INCLUDE_DIR})
            set(CMAKE_REQUIRED_LIBRARIES ${URING_LIBRARY})
            check_symbol_exists(io_uring_prep_cancel64 "liburing.h" HAVE_URING_CANCEL64)
            unset(CMAKE_REQUIRED_INCLUDES)
            unset(CMAKE_REQUIRED_LIBRARIES)
            if(HAVE_URING_CANCEL64)
                message(STATUS "Found liburing: ${URING_LIBRARY}")
                list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${URING_INCLUDE_DIR})
                list(APPEND LIBQORE_OPTIONAL_LIBS ${URING_LIBRARY})
                set(HAVE_IO_URING TRUE)
            else()
                message(STATUS "liburing found but too old (missing io_uring_prep_cancel64, need >= 2.0)")
            endif()
        endif()
    endif()
    if(HAVE_IO_URING)
        message(STATUS "io_uring support enabled")
    else()
        message(STATUS "io_uring support disabled (liburing >= 2.0 not found)")
    endif()
endif()

# HTTP/2 support via nghttp2.  Require the latest stable release supported by
# this source tree; fall back to building that release via FetchContent
# (statically linked) when the system package is missing or older.
#
# This also incorporates the v1.68.1 fix for CVE-2026-27135
# (GHSA-6933-cjhr-5qg6), a DoS via assertion failure in
# nghttp2_session_terminate_session[2] when extension frames (ALTSVC,
# PRIORITY_UPDATE) trigger a follow-on FRAME_SIZE_ERROR.
#
# IMPORTANT: consume the pkg-config IMPORTED_TARGET (PkgConfig::NGHTTP2_PKG),
# NOT the bare ${NGHTTP2_PKG_LIBRARIES} name. The imported target carries the
# full resolved library path plus include dirs, so the linker cannot silently
# pick a different/older libnghttp2 earlier in its default search path - which
# previously produced "undefined reference to nghttp2_session_mem_send2"
# (Http2Session.cpp selects the API by the compile-time NGHTTP2_VERSION_NUM,
# so a header/library skew only surfaced at link time).
qore_third_party_version(nghttp2 NGHTTP2_VERSION)
set(NGHTTP2_FOUND_SYSTEM FALSE)
pkg_check_modules(NGHTTP2_PKG QUIET IMPORTED_TARGET "libnghttp2>=${NGHTTP2_VERSION}")
if (NGHTTP2_PKG_FOUND)
    message(STATUS "Found system nghttp2: ${NGHTTP2_PKG_VERSION}")
    list(APPEND LIBQORE_OPTIONAL_LIBS PkgConfig::NGHTTP2_PKG)
    set(NGHTTP2_FOUND_SYSTEM TRUE)
else()
    # Try to find nghttp2 without pkg-config, applying the same version gate.
    # find_library returns a full path (not a bare name), so this path is not
    # affected by the linker-search-order issue described above.
    find_path(NGHTTP2_INCLUDE_DIR nghttp2/nghttp2.h)
    find_library(NGHTTP2_LIBRARY NAMES nghttp2)
    if (NGHTTP2_INCLUDE_DIR AND NGHTTP2_LIBRARY
            AND EXISTS "${NGHTTP2_INCLUDE_DIR}/nghttp2/nghttp2ver.h")
        file(STRINGS "${NGHTTP2_INCLUDE_DIR}/nghttp2/nghttp2ver.h" _nghttp2_ver
             REGEX "^#define[ \t]+NGHTTP2_VERSION[ \t]+\"")
        if (_nghttp2_ver MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
            set(_nghttp2_system_version "${CMAKE_MATCH_1}")
            if (_nghttp2_system_version VERSION_LESS NGHTTP2_VERSION)
                message(STATUS "system nghttp2 too old (need >= ${NGHTTP2_VERSION}); will build from source")
            else()
                message(STATUS "Found system nghttp2 ${_nghttp2_system_version}: ${NGHTTP2_LIBRARY}")
                list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${NGHTTP2_INCLUDE_DIR})
                list(APPEND LIBQORE_OPTIONAL_LIBS ${NGHTTP2_LIBRARY})
                set(NGHTTP2_FOUND_SYSTEM TRUE)
            endif()
        endif()
    endif()
endif()

if (NOT NGHTTP2_FOUND_SYSTEM)
    if (QORE_REQUIRE_SYSTEM_DEPENDENCIES)
        message(FATAL_ERROR "System nghttp2 >= ${NGHTTP2_VERSION} is required; dependency downloads are disabled")
    endif()
    # Build the latest stable nghttp2 from source via FetchContent.
    # nghttp2 unconditionally creates an add_custom_target(check) like ngtcp2/
    # nghttp3, so we patch it out the same way before add_subdirectory.
    message(STATUS "system nghttp2 not found or too old; building from source (nghttp2 ${NGHTTP2_VERSION})")
    include(FetchContent)

    # Save cache variables we override for the subproject build
    set(_SAVE_NG2_BUILD_TESTING ${BUILD_TESTING})
    set(_SAVE_NG2_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
    set(_SAVE_NG2_BUILD_STATIC_LIBS ${BUILD_STATIC_LIBS})
    set(_SAVE_NG2_ENABLE_LIB_ONLY ${ENABLE_LIB_ONLY})
    set(_SAVE_NG2_ENABLE_DOC ${ENABLE_DOC})
    set(_SAVE_NG2_PIC ${CMAKE_POSITION_INDEPENDENT_CODE})
    set(_QORE_NGHTTP2_DISABLE_FIND_PACKAGE_DEFINED)
    # nghttp2 looks for ngtcp2 and nghttp3 only for its HTTP/3 applications, which a lib-only build does not build;
    # a cached path of an ngtcp2 or nghttp3 that is no longer installed would otherwise fail the configuration
    set(_QORE_NGHTTP2_DISABLED_FIND_PACKAGES Jansson Libevent Jemalloc Libngtcp2 Libnghttp3)
    foreach(_qore_pkg IN LISTS _QORE_NGHTTP2_DISABLED_FIND_PACKAGES)
        set(_qore_var "CMAKE_DISABLE_FIND_PACKAGE_${_qore_pkg}")
        if (DEFINED ${_qore_var})
            list(APPEND _QORE_NGHTTP2_DISABLE_FIND_PACKAGE_DEFINED ${_qore_pkg})
            set("_QORE_NGHTTP2_SAVE_${_qore_pkg}" "${${_qore_var}}")
        endif()
        set(${_qore_var} ON CACHE BOOL "Disable optional ${_qore_pkg} discovery for Qore's nghttp2 lib-only fallback" FORCE)
    endforeach()

    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
    set(ENABLE_LIB_ONLY ON CACHE BOOL "" FORCE)
    # nghttp2's doc/CMakeLists.txt declares sphinx targets named after the output format,
    # one of which is `json` -- which collides with our builtin json module target (CMake
    # target names are global).  We do not build nghttp2's docs, so turn the subdirectory
    # off entirely rather than patching its sources.
    set(ENABLE_DOC OFF CACHE BOOL "" FORCE)
    # Static lib linked into libqore.so needs -fPIC
    set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "" FORCE)

    qore_third_party_source_args(nghttp2 _qore_nghttp2_source)
    FetchContent_Declare(nghttp2
        ${_qore_nghttp2_source}
        ${QORE_FETCHCONTENT_URL_OPTIONS}
        # Patch out the unconditional 'check' target to avoid duplicate-target
        # errors when ngtcp2/nghttp3 are also fetched.
        PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/PatchFetchContentCheckTarget.cmake
        ${QORE_FETCHCONTENT_EXCLUDE_FROM_ALL}
    )
    FetchContent_MakeAvailable(nghttp2)

    # Restore cache variables
    if (DEFINED _SAVE_NG2_BUILD_TESTING)
        set(BUILD_TESTING ${_SAVE_NG2_BUILD_TESTING} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_TESTING CACHE)
    endif()
    if (DEFINED _SAVE_NG2_BUILD_SHARED_LIBS)
        set(BUILD_SHARED_LIBS ${_SAVE_NG2_BUILD_SHARED_LIBS} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_SHARED_LIBS CACHE)
    endif()
    if (DEFINED _SAVE_NG2_BUILD_STATIC_LIBS)
        set(BUILD_STATIC_LIBS ${_SAVE_NG2_BUILD_STATIC_LIBS} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_STATIC_LIBS CACHE)
    endif()
    if (DEFINED _SAVE_NG2_ENABLE_LIB_ONLY)
        set(ENABLE_LIB_ONLY ${_SAVE_NG2_ENABLE_LIB_ONLY} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_LIB_ONLY CACHE)
    endif()
    if (DEFINED _SAVE_NG2_ENABLE_DOC)
        set(ENABLE_DOC ${_SAVE_NG2_ENABLE_DOC} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_DOC CACHE)
    endif()
    if (DEFINED _SAVE_NG2_PIC)
        set(CMAKE_POSITION_INDEPENDENT_CODE ${_SAVE_NG2_PIC} CACHE BOOL "" FORCE)
    else()
        unset(CMAKE_POSITION_INDEPENDENT_CODE CACHE)
    endif()
    foreach(_qore_pkg IN LISTS _QORE_NGHTTP2_DISABLED_FIND_PACKAGES)
        set(_qore_var "CMAKE_DISABLE_FIND_PACKAGE_${_qore_pkg}")
        list(FIND _QORE_NGHTTP2_DISABLE_FIND_PACKAGE_DEFINED ${_qore_pkg} _qore_was_defined)
        if (_qore_was_defined EQUAL -1)
            unset(${_qore_var} CACHE)
            unset(${_qore_var})
        else()
            set(${_qore_var} "${_QORE_NGHTTP2_SAVE_${_qore_pkg}}" CACHE BOOL "" FORCE)
            unset("_QORE_NGHTTP2_SAVE_${_qore_pkg}")
        endif()
    endforeach()
    unset(_QORE_NGHTTP2_DISABLED_FIND_PACKAGES)
    unset(_QORE_NGHTTP2_DISABLE_FIND_PACKAGE_DEFINED)
    unset(_qore_pkg)
    unset(_qore_var)
    unset(_qore_was_defined)

    # nghttp2 generates nghttp2ver.h in the build tree and ships public headers
    # under lib/includes/nghttp2/.
    list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS
        "${nghttp2_SOURCE_DIR}/lib/includes"
        "${nghttp2_BINARY_DIR}/lib/includes"
    )
    # Link against the static target produced when BUILD_STATIC_LIBS=ON.
    list(APPEND LIBQORE_OPTIONAL_LIBS nghttp2_static)
endif()

# QUIC/HTTP/3 support via ngtcp2 + nghttp3
# Try system packages first (pkg-config, then cmake find); fall back to
# building from source via FetchContent when not installed.
qore_third_party_version(ngtcp2 NGTCP2_VERSION)
qore_third_party_version(nghttp3 NGHTTP3_VERSION)

set(QUIC_FOUND_SYSTEM FALSE)
# Consume the pkg-config IMPORTED_TARGETs (PkgConfig::*), NOT the bare
# ${*_PKG_LIBRARIES} names: the imported targets carry full resolved library
# paths plus include dirs, so the linker cannot silently pick a different/
# older libngtcp2/libnghttp3 earlier in its default search path.
pkg_check_modules(NGTCP2_PKG QUIET IMPORTED_TARGET "libngtcp2>=${NGTCP2_VERSION}")
pkg_check_modules(NGTCP2_CRYPTO_OSSL_PKG QUIET IMPORTED_TARGET
    "libngtcp2_crypto_ossl>=${NGTCP2_VERSION}")
pkg_check_modules(NGHTTP3_PKG QUIET IMPORTED_TARGET "libnghttp3>=${NGHTTP3_VERSION}")
set(_ngtcp2_pkg_versions_match TRUE)
if (NGTCP2_PKG_FOUND AND NGTCP2_CRYPTO_OSSL_PKG_FOUND
        AND NOT NGTCP2_PKG_VERSION STREQUAL NGTCP2_CRYPTO_OSSL_PKG_VERSION)
    set(_ngtcp2_pkg_versions_match FALSE)
endif()
if (NGTCP2_PKG_FOUND AND NGTCP2_CRYPTO_OSSL_PKG_FOUND AND NGHTTP3_PKG_FOUND
        AND _ngtcp2_pkg_versions_match)
    message(STATUS "Found system ngtcp2: ${NGTCP2_PKG_VERSION}")
    message(STATUS "Found system ngtcp2_crypto_ossl: ${NGTCP2_CRYPTO_OSSL_PKG_VERSION}")
    message(STATUS "Found system nghttp3: ${NGHTTP3_PKG_VERSION}")
    list(APPEND LIBQORE_OPTIONAL_LIBS PkgConfig::NGTCP2_PKG PkgConfig::NGTCP2_CRYPTO_OSSL_PKG PkgConfig::NGHTTP3_PKG)
    set(QUIC_FOUND_SYSTEM TRUE)
elseif (NOT _ngtcp2_pkg_versions_match)
    message(STATUS "system ngtcp2 core/crypto version mismatch "
        "(${NGTCP2_PKG_VERSION} vs ${NGTCP2_CRYPTO_OSSL_PKG_VERSION}); will build from source")
else()
    # Try to find ngtcp2/nghttp3 without pkg-config
    find_path(NGTCP2_INCLUDE_DIR ngtcp2/ngtcp2.h)
    find_library(NGTCP2_LIBRARY NAMES ngtcp2)
    find_library(NGTCP2_CRYPTO_OSSL_LIBRARY NAMES ngtcp2_crypto_ossl)
    find_path(NGHTTP3_INCLUDE_DIR nghttp3/nghttp3.h)
    find_library(NGHTTP3_LIBRARY NAMES nghttp3)
    if (NGTCP2_INCLUDE_DIR AND NGTCP2_LIBRARY AND NGTCP2_CRYPTO_OSSL_LIBRARY AND NGHTTP3_INCLUDE_DIR AND NGHTTP3_LIBRARY
            AND EXISTS "${NGTCP2_INCLUDE_DIR}/ngtcp2/version.h"
            AND EXISTS "${NGHTTP3_INCLUDE_DIR}/nghttp3/version.h")
        # Apply the same version gates when pkg-config is unavailable.  The
        # ngtcp2 crypto backend is built and released with ngtcp2 and must be
        # kept at the same version.
        file(STRINGS "${NGTCP2_INCLUDE_DIR}/ngtcp2/version.h" _ngtcp2_ver
             REGEX "^#define[ \t]+NGTCP2_VERSION[ \t]+\"")
        file(STRINGS "${NGHTTP3_INCLUDE_DIR}/nghttp3/version.h" _nghttp3_ver
             REGEX "^#define[ \t]+NGHTTP3_VERSION[ \t]+\"")
        set(_quic_versions_current TRUE)
        if (_ngtcp2_ver MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
            set(_ngtcp2_system_version "${CMAKE_MATCH_1}")
            if (_ngtcp2_system_version VERSION_LESS NGTCP2_VERSION)
                message(STATUS "ngtcp2 version too old (need >= ${NGTCP2_VERSION}); will build from source")
                set(_quic_versions_current FALSE)
            endif()
        else()
            set(_quic_versions_current FALSE)
        endif()
        if (_nghttp3_ver MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
            set(_nghttp3_system_version "${CMAKE_MATCH_1}")
            if (_nghttp3_system_version VERSION_LESS NGHTTP3_VERSION)
                message(STATUS "nghttp3 version too old (need >= ${NGHTTP3_VERSION}); will build from source")
                set(_quic_versions_current FALSE)
            endif()
        else()
            set(_quic_versions_current FALSE)
        endif()
        if (_quic_versions_current)
            message(STATUS "Found ngtcp2 ${_ngtcp2_system_version}: ${NGTCP2_LIBRARY}")
            message(STATUS "Found ngtcp2_crypto_ossl ${_ngtcp2_system_version}: ${NGTCP2_CRYPTO_OSSL_LIBRARY}")
            message(STATUS "Found nghttp3 ${_nghttp3_system_version}: ${NGHTTP3_LIBRARY}")
            list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS ${NGTCP2_INCLUDE_DIR} ${NGHTTP3_INCLUDE_DIR})
            list(APPEND LIBQORE_OPTIONAL_LIBS ${NGTCP2_LIBRARY} ${NGTCP2_CRYPTO_OSSL_LIBRARY} ${NGHTTP3_LIBRARY})
            set(QUIC_FOUND_SYSTEM TRUE)
        endif()
    endif()
endif()

if (NOT QUIC_FOUND_SYSTEM)
    if (QORE_REQUIRE_SYSTEM_DEPENDENCIES)
        message(FATAL_ERROR "System ngtcp2 and ngtcp2_crypto_ossl >= ${NGTCP2_VERSION}, and nghttp3 >= ${NGHTTP3_VERSION}, are required; dependency downloads are disabled")
    endif()
    # Build ngtcp2 and nghttp3 from source via FetchContent.
    # We use FetchContent_Populate + manual add_subdirectory because both
    # projects unconditionally create an add_custom_target(check) which
    # causes a fatal CMake duplicate-target error when both are present.
    # Patching the downloaded sources removes the conflicting target.
    message(STATUS "ngtcp2/nghttp3 not found on system; building from source (ngtcp2 ${NGTCP2_VERSION}, nghttp3 ${NGHTTP3_VERSION})")
    include(FetchContent)

    # Save cache variables that we override for subproject builds
    set(_SAVE_BUILD_TESTING ${BUILD_TESTING})
    set(_SAVE_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
    set(_SAVE_ENABLE_LIB_ONLY ${ENABLE_LIB_ONLY})
    set(_SAVE_ENABLE_SHARED_LIB ${ENABLE_SHARED_LIB})
    set(_SAVE_ENABLE_STATIC_LIB ${ENABLE_STATIC_LIB})
    set(_SAVE_ENABLE_OPENSSL ${ENABLE_OPENSSL})
    set(_SAVE_ENABLE_GNUTLS ${ENABLE_GNUTLS})
    set(_SAVE_CMAKE_POSITION_INDEPENDENT_CODE ${CMAKE_POSITION_INDEPENDENT_CODE})

    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(ENABLE_LIB_ONLY ON CACHE BOOL "" FORCE)
    # Force static libraries for nghttp3/ngtcp2 to avoid runtime conflicts
    # with older system-installed shared libraries
    set(ENABLE_SHARED_LIB OFF CACHE BOOL "" FORCE)
    set(ENABLE_STATIC_LIB ON CACHE BOOL "" FORCE)
    # Static libraries linked into libqore.so need -fPIC
    set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "" FORCE)

    # --- nghttp3 (must come before ngtcp2) ---
    # Patch out the unconditional 'check' target that conflicts in multi-FetchContent builds
    qore_third_party_source_args(nghttp3 _qore_nghttp3_source)
    FetchContent_Declare(nghttp3
        ${_qore_nghttp3_source}
        ${QORE_FETCHCONTENT_URL_OPTIONS}
        PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/PatchFetchContentCheckTarget.cmake
        ${QORE_FETCHCONTENT_EXCLUDE_FROM_ALL}
    )
    FetchContent_MakeAvailable(nghttp3)
    # its WARNCFLAGS give its sources -Winline
    qore_third_party_disable_warnings("${nghttp3_SOURCE_DIR}" WARNINGS inline)

    # --- ngtcp2 (with OpenSSL crypto backend) ---
    set(ENABLE_OPENSSL ON CACHE BOOL "" FORCE)
    set(ENABLE_GNUTLS OFF CACHE BOOL "" FORCE)
    qore_third_party_source_args(ngtcp2 _qore_ngtcp2_source)
    # Only the ossl backend is used; the quictls and LibreSSL backends that ENABLE_OPENSSL also covers are reported
    # as status messages rather than warnings (see cmake/PatchNgtcp2OpenSslForkNotices.cmake)
    FetchContent_Declare(ngtcp2
        ${_qore_ngtcp2_source}
        ${QORE_FETCHCONTENT_URL_OPTIONS}
        PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/PatchFetchContentCheckTarget.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/PatchNgtcp2OpenSslForkNotices.cmake
        ${QORE_FETCHCONTENT_EXCLUDE_FROM_ALL}
    )
    FetchContent_MakeAvailable(ngtcp2)
    # its WARNCFLAGS give its sources -Winline; GCC reports two maybe-uninitialized values in a Debug build
    qore_third_party_disable_warnings("${ngtcp2_SOURCE_DIR}" WARNINGS inline GCC_WARNINGS maybe-uninitialized)

    # Restore cache variables
    if (DEFINED _SAVE_BUILD_TESTING)
        set(BUILD_TESTING ${_SAVE_BUILD_TESTING} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_TESTING CACHE)
    endif()
    if (DEFINED _SAVE_BUILD_SHARED_LIBS)
        set(BUILD_SHARED_LIBS ${_SAVE_BUILD_SHARED_LIBS} CACHE BOOL "" FORCE)
    else()
        unset(BUILD_SHARED_LIBS CACHE)
    endif()
    if (DEFINED _SAVE_ENABLE_LIB_ONLY)
        set(ENABLE_LIB_ONLY ${_SAVE_ENABLE_LIB_ONLY} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_LIB_ONLY CACHE)
    endif()
    if (DEFINED _SAVE_ENABLE_SHARED_LIB)
        set(ENABLE_SHARED_LIB ${_SAVE_ENABLE_SHARED_LIB} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_SHARED_LIB CACHE)
    endif()
    if (DEFINED _SAVE_ENABLE_STATIC_LIB)
        set(ENABLE_STATIC_LIB ${_SAVE_ENABLE_STATIC_LIB} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_STATIC_LIB CACHE)
    endif()
    if (DEFINED _SAVE_ENABLE_OPENSSL)
        set(ENABLE_OPENSSL ${_SAVE_ENABLE_OPENSSL} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_OPENSSL CACHE)
    endif()
    if (DEFINED _SAVE_ENABLE_GNUTLS)
        set(ENABLE_GNUTLS ${_SAVE_ENABLE_GNUTLS} CACHE BOOL "" FORCE)
    else()
        unset(ENABLE_GNUTLS CACHE)
    endif()
    if (DEFINED _SAVE_CMAKE_POSITION_INDEPENDENT_CODE)
        set(CMAKE_POSITION_INDEPENDENT_CODE ${_SAVE_CMAKE_POSITION_INDEPENDENT_CODE} CACHE BOOL "" FORCE)
    else()
        unset(CMAKE_POSITION_INDEPENDENT_CODE CACHE)
    endif()

    # Add FetchContent include directories explicitly.
    # Target-based include propagation via INTERFACE_INCLUDE_DIRECTORIES can fail
    # when cmake targets are mixed into the QORE_LIBS list variable, so we add
    # the source/build include paths directly.
    list(APPEND LIBQORE_OPTIONAL_INCLUDE_DIRS
        "${nghttp3_SOURCE_DIR}/lib/includes"
        "${nghttp3_BINARY_DIR}/lib/includes"
        "${ngtcp2_SOURCE_DIR}/lib/includes"
        "${ngtcp2_BINARY_DIR}/lib/includes"
        "${ngtcp2_SOURCE_DIR}/crypto/includes"
        "${ngtcp2_BINARY_DIR}/crypto/includes"
    )

    # Link against the FetchContent-built static library targets.
    # nghttp3/ngtcp2 use "_static" suffix for static targets when
    # ENABLE_STATIC_LIB=ON and ENABLE_SHARED_LIB=OFF.
    # ngtcp2_static is not named: ngtcp2_crypto_ossl_static links it, so CMake places it after the crypto library,
    # where the static link needs it; naming it as well put it on the link line twice, which the macOS linker warns
    # about ("ignoring duplicate libraries")
    list(APPEND LIBQORE_OPTIONAL_LIBS ngtcp2_crypto_ossl_static nghttp3_static)
endif()

if (WIN32 OR MINGW OR MSYS)
    SET(CMAKE_DL_LIBS dl)
    SET(MPFR_LIBRARIES mpfr)
    SET(GMP_LIBRARIES gmp)
    SET(OPENSSL_LIBRARIES ssl crypto)
    SET(WINSOCKET_LIBRARIES ws2_32)
    SET(NO_SIGNAL_HANDLING ON)
endif (WIN32 OR MINGW OR MSYS)

create_git_revision()

# check for C++20 (default member initializers for bit-fields require C++20)
include(CheckCXXCompilerFlag)
CHECK_CXX_COMPILER_FLAG("-std=c++20" COMPILER_SUPPORTS_CXX20)
if(COMPILER_SUPPORTS_CXX20)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++20")
    set(HAVE_CXX20 true)
    set(HAVE_CXX17 true)
else()
    message(FATAL_ERROR "The compiler ${CMAKE_CXX_COMPILER} has no C++20 support. Please use a different C++ compiler.")
endif()

# check if we need libatomic
check_cxx_atomic()

# other checks
qore_os_checks()
qore_mpfr_checks()

qore_check_headers_cxx(arpa/inet.h cxxabi.h dlfcn.h fcntl.h getopt.h glob.h grp.h iconv.h inttypes.h linux/if_packet.h memory.h netdb.h
    netinet/in.h netinet/tcp.h poll.h pwd.h spawn.h stdbool.h stddef.h stdint.h stdlib.h string.h strings.h sys/select.h
    sys/socket.h sys/socket.h sys/stat.h sys/statvfs.h sys/time.h sys/types.h sys/un.h sys/wait.h termios.h umem.h
    unistd.h vfork.h winsock2.h ws2tcpip.h
)

# Build the documentation environment after feature detection. On a fresh
# configure HAVE_TERMIOS_H does not exist before the header checks; consulting
# it earlier made Logger documentation change on the second configure.
set(QORE_DOC_DEFINES_LIST QORE_QDX_RUN)
if (WIN32 OR MSYS OR MINGW)
    list(APPEND QORE_DOC_DEFINES_LIST Windows)
else (WIN32 OR MSYS OR MINGW)
    list(APPEND QORE_DOC_DEFINES_LIST Unix)
endif (WIN32 OR MSYS OR MINGW)
if (${QORE_BUILD_TYPE_LWR} MATCHES "debug")
    list(APPEND QORE_DOC_DEFINES_LIST QoreDebug)
endif ()
if (DEFINED HAVE_TERMIOS_H AND HAVE_TERMIOS_H)
    list(APPEND QORE_DOC_DEFINES_LIST HAVE_TERMIOS)
endif ()
string(REPLACE ";" "," QORE_DOC_DEFINES "${QORE_DOC_DEFINES_LIST}")
if (DEFINED ENV{QORE_DOC_DEFINES})
    set(_QORE_DOC_DEFINES_ENV "$ENV{QORE_DOC_DEFINES}")
    string(REGEX REPLACE "[ \t\r\n]+" "," _QORE_DOC_DEFINES_ENV "${_QORE_DOC_DEFINES_ENV}")
    if (QORE_DOC_DEFINES AND _QORE_DOC_DEFINES_ENV)
        set(QORE_DOC_DEFINES "${QORE_DOC_DEFINES},${_QORE_DOC_DEFINES_ENV}")
    elseif (_QORE_DOC_DEFINES_ENV)
        set(QORE_DOC_DEFINES "${_QORE_DOC_DEFINES_ENV}")
    endif ()
endif ()
set(QORE_DOCS_ENV "QORE_MODULE_DIR=${QORE_MODULE_DIR_FOR_DOCS}" "QORE_MODULE_DIR_ONLY=1"
    "QORE_DOC_DEFINES=${QORE_DOC_DEFINES}")

check_cxx_source_compiles("#include <sys/stat.h>
int main() {
    struct stat value {};
    return value.st_atim.tv_nsec + value.st_mtim.tv_nsec + value.st_ctim.tv_nsec;
}"
HAVE_STRUCT_STAT_ST_TIM)
check_cxx_source_compiles("#include <sys/stat.h>
int main() {
    struct stat value {};
    return value.st_atimespec.tv_nsec + value.st_mtimespec.tv_nsec
        + value.st_ctimespec.tv_nsec;
}"
HAVE_STRUCT_STAT_ST_TIMESPEC)

# POSIX.1-2008 per-thread locales, used by q_strtod() to parse floating-point text in the
# classic locale no matter what an embedding application or an external module has done with
# setlocale() (issue 1556).  Checked by compiling rather than by symbol lookup because the
# declarations live in <xlocale.h> on Darwin and in <locale.h> elsewhere.
check_cxx_source_compiles("#include <clocale>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#include <cstdlib>
int main() {
    locale_t classic = newlocale(LC_ALL_MASK, \"C\", (locale_t)0);
    locale_t prev = uselocale(classic);
    double rv = strtod(\"1.5\", nullptr);
    uselocale(prev);
    freelocale(classic);
    return rv > 0.0 ? 0 : 1;
}"
HAVE_USELOCALE)

# LLVM 23 split BranchInst into UncondBrInst / CondBrInst and deprecated
# BranchInst::Create(BasicBlock*, BasicBlock*) and BranchInst::isUnconditional()
# (qore#8387).  Detect llvm::UncondBrInst and llvm::CondBrInst, the classes that the
# code uses under QORE_LLVM_HAVE_UNCONDBRINST, by compiling against the resolved LLVM
# headers rather than guessing a major version; use STATIC_LIBRARY so the probe
# does not need to link libLLVM (LLVM headers reference DisableABIBreakingChecks).
# examples/test/runner/test_llvm_branch_inst.py checks that BranchInst is used only
# for the LLVM versions without them, and that this probe tests each LLVM 23 branch
# class that the code uses.
include(CMakePushCheckState)
cmake_push_check_state()
list(APPEND CMAKE_REQUIRED_INCLUDES ${LLVM_INCLUDE_DIRS})
set(_qore_saved_try_compile_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
check_cxx_source_compiles("#include <llvm/IR/Instructions.h>
#include <llvm/Support/Casting.h>
int main() {
    llvm::BasicBlock* bb = nullptr;
    llvm::Instruction* inst = nullptr;
    using CreateTy = decltype(llvm::UncondBrInst::Create(bb, bb));
    using CastTy = decltype(llvm::dyn_cast_or_null<llvm::UncondBrInst>(inst));
    using SuccTy = decltype(llvm::dyn_cast_or_null<llvm::UncondBrInst>(inst)->getSuccessor(0));
    using CondCreateTy = decltype(llvm::CondBrInst::Create(nullptr, bb, bb));
    using CondCastTy = decltype(llvm::dyn_cast_or_null<llvm::CondBrInst>(inst));
    using CondSuccTy = decltype(llvm::dyn_cast_or_null<llvm::CondBrInst>(inst)->getSuccessor(0));
    (void)sizeof(CreateTy);
    (void)sizeof(CastTy);
    (void)sizeof(SuccTy);
    (void)sizeof(CondCreateTy);
    (void)sizeof(CondCastTy);
    (void)sizeof(CondSuccTy);
    return 0;
}"
QORE_LLVM_HAVE_UNCONDBRINST)
if(_qore_saved_try_compile_type)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_qore_saved_try_compile_type}")
else()
    unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
endif()
unset(_qore_saved_try_compile_type)
cmake_pop_check_state()

# net/if_dl.h is not self-contained
include(CheckIncludeFiles)
check_include_files("sys/types.h;sys/socket.h;net/if_dl.h" HAVE_NET_IF_DL_H)

# optional Valgrind client-request header for automatic PCRE2 JIT disabling under Valgrind (qore#8475)
include(CheckIncludeFile)
check_include_file(valgrind/valgrind.h HAVE_VALGRIND_VALGRIND_H)

# the debug hook dbg_reset_socket() reads the receive window that the peer of a TCP socket last advertised: the
# tcpi_snd_wnd member of struct tcp_info (Linux) or of struct tcp_connection_info (macOS)
include(CheckStructHasMember)
check_struct_has_member("struct tcp_info" tcpi_snd_wnd "sys/types.h;sys/socket.h;netinet/in.h;netinet/tcp.h"
    HAVE_TCP_INFO_TCPI_SND_WND LANGUAGE CXX)
check_struct_has_member("struct tcp_connection_info" tcpi_snd_wnd
    "sys/types.h;sys/socket.h;netinet/in.h;netinet/tcp.h" HAVE_TCP_CONNECTION_INFO_TCPI_SND_WND LANGUAGE CXX)

qore_search_libs(LIBQORE_LIBS setsockopt socket)
qore_search_libs(LIBQORE_LIBS gethostbyname nsl)
qore_search_libs(LIBQORE_LIBS clock_gettime rt)

set(CMAKE_REQUIRED_LIBRARIES ${CMAKE_CXX_IMPLICIT_LINK_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT} ${LIBQORE_LIBS})
qore_check_funcs(
    access alarm atoll bzero chown clock_gettime doprnt epoll_pwait2 exp2 floor fork fsync getaddrinfo getegid geteuid
    getgid getgrgid_r getgrnam_r getgroups gethostbyaddr gethostbyname gethostname getifaddrs getnameinfo getppid
    getpwnam_r getpwuid_r getrlimit getsockopt gettimeofday getuid glob gmtime_r inet_ntop inet_pton isblank kill lchown
    localtime_r link_ntoa lstat memmem memmove memrchr memset mkfifo mkfifo nanosleep pipe2 poll ppoll posix_spawn
    pthread_attr_getstack pthread_attr_getstacksize pthread_getcpuclockid
    pthread_get_name_np pthread_get_stacksize_np pthread_getname_np putenv random
    readlink realloc realpath regcomp round select setegid setegid setenv
    seteuid seteuid setgid setgroups setsid setsockopt setuid setuid sigtimedwait sleep socket
    strcasecmp strcasestr strchr strdup strerror strncasecmp strspn strstr
    strtoll strtol symlink system tbbmalloc timegm unsetenv usleep vfork vprintf
)
# the atomic rename without replacing the target of rename_no_replace() (qore#8069): renameat2() on Linux (glibc 2.28
# and later; otherwise the system call), renameatx_np() on macOS
check_cxx_symbol_exists(renameat2 stdio.h HAVE_RENAMEAT2)
check_cxx_symbol_exists(renameatx_np stdio.h HAVE_RENAMEATX_NP)
qore_func_strerror_r()
qore_gethost_checks()
qore_find_pthread_setname_np()
qore_find_pthread_getattr_np()
unset(CMAKE_REQUIRED_LIBRARIES)

qore_other_checks()
qore_dlcpp_check()
qore_stl_hash_map(include/qore/hash_map_include.h)
qore_stl_slist(include/qore/slist_include.h)
qore_cpu_checks()
qore_assembler_files()

# issue #2897 make build reproducible by omitting the hostname if possible
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    execute_process(COMMAND uname -smpo OUTPUT_VARIABLE QORE_BUILD_HOST OUTPUT_STRIP_TRAILING_WHITESPACE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "SunOS")
    execute_process(COMMAND uname -spirv OUTPUT_VARIABLE QORE_BUILD_HOST OUTPUT_STRIP_TRAILING_WHITESPACE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    execute_process(COMMAND uname -smr OUTPUT_VARIABLE QORE_BUILD_HOST OUTPUT_STRIP_TRAILING_WHITESPACE)
else()
    execute_process(COMMAND uname -a OUTPUT_VARIABLE QORE_BUILD_HOST OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()

if("${CMAKE_SIZEOF_VOID_P}" EQUAL "8")
   set(TARGET_BITS 64)
else()
   set(TARGET_BITS 32)
endif()

if(NOT DEFINED NO_SIGNAL_HANDLING)
   set(HAVE_SIGNAL_HANDLING true)
endif()

# prepare scanner and parser targets
# The separate CHECK_GRAMMAR_CONFLICTS target validates the one documented
# reduce/reduce conflict, so do not duplicate that expected diagnostic here.
if(BISON_VERSION VERSION_GREATER_EQUAL 3.0)
    bison_target(qoreparser lib/parser.ypp ${CMAKE_CURRENT_BINARY_DIR}/parser.cpp
        COMPILE_FLAGS "-Wno-deprecated -Wno-conflicts-rr")
else()
    bison_target(qoreparser lib/parser.ypp ${CMAKE_CURRENT_BINARY_DIR}/parser.cpp)
endif()
# Flex line directives must identify the source independently of the compiler's
# build-directory working directory, including in separate RPM debug sources.
flex_target(qorescanner "${CMAKE_CURRENT_SOURCE_DIR}/lib/scanner.lpp"
    ${CMAKE_CURRENT_BINARY_DIR}/scanner.cpp COMPILE_FLAGS --nowarn)
add_flex_bison_dependency(qorescanner qoreparser)

# Enforce the parser grammar conflict budget (0 shift/reduce, 2 reduce/reduce).  Re-runs whenever
# parser.ypp changes and fails the build if ambiguity is (re)introduced — see
# cmake/check-grammar-conflicts.sh and the conflict comment in lib/parser.ypp.
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/.grammar-conflicts-ok
    COMMAND ${CMAKE_COMMAND} -E env sh
            ${CMAKE_SOURCE_DIR}/cmake/check-grammar-conflicts.sh
            ${CMAKE_SOURCE_DIR}/lib/parser.ypp
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_CURRENT_BINARY_DIR}/.grammar-conflicts-ok
    DEPENDS ${CMAKE_SOURCE_DIR}/lib/parser.ypp
            ${CMAKE_SOURCE_DIR}/cmake/check-grammar-conflicts.sh
    COMMENT "Checking parser grammar conflict budget"
    VERBATIM
)
add_custom_target(CHECK_GRAMMAR_CONFLICTS
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/.grammar-conflicts-ok)

# qpp
if(NOT HAVE_GETOPT_H)
set(QPP_GETOPT_LONG_SRC lib/getopt_long.cpp)
endif()
add_executable(qpp
    lib/qpp.cpp
    ${QPP_GETOPT_LONG_SRC}
)
target_compile_definitions(qpp PUBLIC HAVE_UNIX_CONFIG_H)
# just fake qpp for macro
set(QORE_QPP_EXECUTABLE ${CMAKE_BINARY_DIR}/qpp)

# malformed documentation tables are silently emitted as literal text, so they must fail the build
# in this repo; see design/doc-tables.md
option(QORE_DOX_TABLE_STRICT "treat malformed documentation tables as errors" ON)

# libqore generators

# Extend LIBQORE_QPP_SRC with optional sources BEFORE the wrap + QPP_GENERATED_FILES
# target are created, so the generated .cpp files are part of the build graph.
# Allocation tracking adds ql_alloc_tracking.qpp when -DENABLE_ALLOC_TRACKING=ON.
# (The corresponding AllocTracking.cpp and QORE_HAVE_ALLOC_TRACKING define are set
# later — see the matching if-block in this file.)
# The functional domains of the builtins of every configuration are covered by the AOT runtime identity (qore#7508); the
# optional sources are left out of it, so that the identity does not depend on the configuration: a module that calls
# their builtins records their domains itself, and a build without them cannot run it.
set(_qore_builtin_domain_qpp_src ${LIBQORE_QPP_SRC} ${PSEUDO_QPP_SRC})
if (ENABLE_ALLOC_TRACKING AND Backtrace_FOUND)
    set(LIBQORE_QPP_SRC ${LIBQORE_QPP_SRC} lib/ql_alloc_tracking.qpp)
endif ()

qore_wrap_qpp_value(LIBQORE_QPP_CPP_SRC DOXLIST QPP_DOX_SRC METALIST QPP_META_SRC APILIST QPP_API_SRC
    ${LIBQORE_QPP_SRC})
qore_wrap_qpp_value(PSEUDO_QPP_CPP_SRC DOXLIST QPP_DOX_SRC METALIST QPP_META_SRC APILIST QPP_API_SRC
    ${PSEUDO_QPP_SRC})

# the API metadata files too, which qore-builtin-api-identity reads after this target (qore#7183)
add_custom_target(QPP_GENERATED_FILES DEPENDS ${LIBQORE_QPP_CPP_SRC} ${PSEUDO_QPP_CPP_SRC} ${QPP_API_SRC})

# install qpp metadata files into per-module subdirectory
install(FILES ${QPP_META_SRC}
        DESTINATION ${CMAKE_INSTALL_DATADIR}/qore/metadata/core
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
add_custom_target(BISON_GENERATED_FILES DEPENDS ${BISON_qoreparser_OUTPUTS})
add_custom_target(FLEX_GENERATED_FILES DEPENDS ${FLEX_qorescanner_OUTPUTS})

set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

set(LIBQORE_CPP_SRC
    ${CMAKE_CURRENT_BINARY_DIR}/parser.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/scanner.cpp
    lib/BarewordNode.cpp
    lib/SelfVarrefNode.cpp
    lib/StaticClassVarRefNode.cpp
    lib/lvalue_ref.cpp
    lib/ReferenceNode.cpp
    lib/BackquoteNode.cpp
    lib/ContextrefNode.cpp
    lib/ComplexContextrefNode.cpp
    lib/ContextRowNode.cpp
    lib/ClassRefNode.cpp
    lib/ScopedRefNode.cpp
    lib/AbstractQoreNode.cpp
    lib/QoreStringNode.cpp
    lib/DateTimeNode.cpp
    lib/qore_date_private.cpp
    lib/QoreHashNode.cpp
    lib/QoreBufferNode.cpp
    lib/QoreColumnarResult.cpp
    lib/BinaryNode.cpp
    lib/QoreNumberNode.cpp
    lib/QoreNullNode.cpp
    lib/QoreNothingNode.cpp
    lib/VarRefNode.cpp
    lib/FunctionCallNode.cpp
    lib/NewComplexTypeNode.cpp
    lib/QoreParseHashNode.cpp
    lib/QoreClosureParseNode.cpp
    lib/QoreClosureNode.cpp
    lib/QoreImplicitArgumentNode.cpp
    lib/QoreImplicitElementNode.cpp
    lib/Function.cpp
    lib/GlobalVariableList.cpp
    lib/FunctionList.cpp
    lib/AbstractStatement.cpp
    lib/OnBlockExitStatement.cpp
    lib/ExpressionStatement.cpp
    lib/ReturnStatement.cpp
    lib/StatementBlock.cpp
    lib/ContextStatement.cpp
    lib/SummarizeStatement.cpp
    lib/IfStatement.cpp
    lib/WhileStatement.cpp
    lib/DoWhileStatement.cpp
    lib/ForStatement.cpp
    lib/ForEachStatement.cpp
    lib/TryStatement.cpp
    lib/QoreCompletionAnalysis.cpp
    lib/RethrowStatement.cpp
    lib/ThrowStatement.cpp
    lib/AssertStatement.cpp
    lib/DebugStatement.cpp
    lib/SwitchStatement.cpp
    lib/Variable.cpp
    lib/support.cpp
    lib/QoreType.cpp
    lib/ModuleManager.cpp
    lib/QorePluginRegistry.cpp
    lib/QoreException.cpp
    lib/ExceptionSink.cpp
    lib/QoreStandardException.cpp
    lib/QoreXSinkException.cpp
    lib/QoreClass.cpp
    lib/QoreClassGivenArgs.cpp
    lib/QorePseudoNoArgsCalls.cpp
    lib/TypedHashDecl.cpp
    lib/QoreEnumDecl.cpp
    lib/QoreReflection.cpp
    lib/Context.cpp
    lib/FindNode.cpp
    lib/charset.cpp
    lib/unicode-charmaps.cpp
    lib/ThreadClosureVariableStack.cpp
    lib/ThreadLocalVariableData.cpp
    lib/WeakReferenceNode.cpp
    lib/WeakListReferenceNode.cpp
    lib/WeakHashReferenceNode.cpp
    lib/QoreProgram.cpp
    lib/QoreDataBreakpoint.cpp
    lib/QoreProgramHelper.cpp
    lib/ProgramThreadHub.cpp
    lib/QoreNamespace.cpp
    lib/QoreNet.cpp
    lib/QoreURL.cpp
    lib/QoreFile.cpp
    lib/QoreDir.cpp
    lib/QoreSocket.cpp
    lib/QoreHttpBodyCharset.cpp
    lib/SocketSyncPoll.cpp
    lib/QorePollCompat.cpp
    lib/QoreEventLoop.cpp
    lib/QoreEventNotifier.cpp
    lib/QoreIoUring.cpp
    lib/QoreLoggerBridge.cpp
    lib/QoreAsyncIoLogger.cpp
    lib/QoreFdStreambuf.cpp
    lib/AsyncIoControllerPriv.cpp
    lib/QoreHttpClientConnectionBase.cpp
    lib/QoreHttp1ClientConnection.cpp
    lib/QoreHttp2ClientConnection.cpp
    lib/QoreHttp3ClientConnection.cpp
    lib/QoreHttpClientConnectionManagerBase.cpp
    lib/HttpClientEventSink.cpp
    lib/NegotiatingConnectionPollOp.cpp
    lib/QoreSandboxManager.cpp
    lib/QoreSandboxLimits.cpp
    lib/QoreWatchdog.cpp
    lib/QoreSandboxMemory.cpp
    lib/DateTime.cpp
    lib/QoreLib.cpp
    lib/qore_git_revision.cpp
    lib/qore_aot_runtime_identity.cpp
    lib/QoreTimeZoneManager.cpp
    lib/QoreString.cpp
    lib/QoreObject.cpp
    lib/RSet.cpp
    lib/RSection.cpp
    lib/QoreParseListNode.cpp
    lib/QoreListNode.cpp
    lib/qore-main.cpp
    lib/QoreModuleIsolation.cpp
    lib/QoreGetOpt.cpp
    lib/QoreFtpClient.cpp
    lib/DBI.cpp
    lib/ConstantList.cpp
    lib/QoreClassList.cpp
    lib/HashDeclList.cpp
    lib/EnumList.cpp
    lib/RuntimeConfig.cpp
    lib/thread.cpp
    lib/AbstractThreadResource.cpp
    lib/ThreadResourceList.cpp
    lib/VRMutex.cpp
    lib/VLock.cpp
    lib/QoreRWLock.cpp
    lib/AbstractSmartLock.cpp
    lib/SmartMutex.cpp
    lib/Datasource.cpp
    lib/SqlMutationContext.cpp
    lib/DatasourcePool.cpp
    lib/ConnectionPool.cpp
    lib/ManagedDatasource.cpp
    lib/SQLStatement.cpp
    lib/QoreSQLStatement.cpp
    lib/ExecArgList.cpp
    lib/CallReferenceNode.cpp
    lib/NamedScope.cpp
    lib/RWLock.cpp
    lib/QoreSSLBase.cpp
    lib/QoreSSLCertificate.cpp
    lib/QoreSSLPrivateKey.cpp
    lib/QoreSocketObject.cpp
    lib/HttpFastRoutes.cpp
    lib/HttpFastRequest.cpp
    lib/QoreCondition.cpp
    lib/QoreModuleCppApi.cpp
    lib/QoreQueue.cpp
    lib/QoreQueueHelper.cpp
    lib/QoreRegex.cpp
    lib/QoreRegexBase.cpp
    lib/QoreRegexSubst.cpp
    lib/QoreTransliteration.cpp
    lib/Sequence.cpp
    lib/QoreReferenceCounter.cpp
    lib/QoreHTTPClient.cpp
    lib/QoreHttpClientObject.cpp
    lib/ParseOptionMap.cpp
    lib/QoreParseOptions.cpp
    lib/SystemEnvironment.cpp
    lib/QoreForkHandlers.cpp
    lib/QoreCounter.cpp
    lib/QoreLazyShared.cpp
    lib/QoreFuture.cpp
    lib/QorePollOperationValues.cpp
    lib/ReferenceArgumentHelper.cpp
    lib/ReferenceHelper.cpp
    lib/QoreTypeInfo.cpp
    lib/QoreTypeTombstone.cpp
    lib/QorePendingClass.cpp
    lib/QoreTypeSpecMatchRegistry.cpp
    lib/QoreIRExprRegistry.cpp
    lib/JITRuntime.cpp
    lib/JITRuntimeGivenArgs.cpp
    lib/JITRuntimeTakeOver.cpp
    lib/QoreIRInterpreter.cpp
    lib/QoreIRInterpreterGivenArgs.cpp
    lib/QoreIRIntrinsic.cpp
    lib/QoreIRBuilder.cpp
    lib/QoreIRAnalysis.cpp
    lib/QoreIRLowering.cpp
    lib/QoreIRToLLVM.cpp
    lib/QoreIRToLLVMOwnedEntries.cpp
    lib/QoreAOTStringRuntime.cpp
    lib/QoreIRFrameCheck.cpp
    lib/QoreIRVerifier.cpp
    lib/QoreIRTakeOver.cpp
    lib/QoreAOT.cpp
    lib/QoreAOTBatchMemory.cpp
    lib/QoreAOTRuntime.cpp
    lib/QoreAOTBinary.cpp
    lib/QoreAOTInstRegistry.cpp
    lib/QoreAOTExprRegistry.cpp
    lib/QoreAOTExprSlotRegistry.cpp
    lib/QoreAOTExprNodeRegistry.cpp
    lib/QoreIRPrinter.cpp
    lib/QoreJIT.cpp
    lib/QoreParseContext.cpp
    lib/QoreDeleteOperatorNode.cpp
    lib/QoreRemoveOperatorNode.cpp
    lib/QoreSpliceOperatorNode.cpp
    lib/QoreExtractOperatorNode.cpp
    lib/QoreCastOperatorNode.cpp
    lib/QoreUnaryMinusOperatorNode.cpp
    lib/QoreUnaryPlusOperatorNode.cpp
    lib/QoreReadReferenceOperatorNode.cpp
    lib/QoreLogicalNotOperatorNode.cpp
    lib/QoreDotEvalOperatorNode.cpp
    lib/QoreLogicalEqualsOperatorNode.cpp
    lib/QoreLogicalAbsoluteEqualsOperatorNode.cpp
    lib/QoreModuloOperatorNode.cpp
    lib/QoreBinaryAndOperatorNode.cpp
    lib/QoreBinaryNotOperatorNode.cpp
    lib/QoreBinaryOrOperatorNode.cpp
    lib/QoreBinaryXorOperatorNode.cpp
    lib/QoreShiftLeftOperatorNode.cpp
    lib/QoreShiftRightOperatorNode.cpp
    lib/QoreExistsOperatorNode.cpp
    lib/QoreElementsOperatorNode.cpp
    lib/QoreInstanceOfOperatorNode.cpp
    lib/QoreHashObjectDereferenceOperatorNode.cpp
    lib/QoreRegexMatchOperatorNode.cpp
    lib/QoreRegexNMatchOperatorNode.cpp
    lib/QoreRegexExtractOperatorNode.cpp
    lib/QoreRegexSubstOperatorNode.cpp
    lib/QoreTransliterationOperatorNode.cpp
    lib/QoreAssignmentOperatorNode.cpp
    lib/QoreListAssignmentOperatorNode.cpp
    lib/QorePlusEqualsOperatorNode.cpp
    lib/QoreIntPlusEqualsOperatorNode.cpp
    lib/QoreMinusEqualsOperatorNode.cpp
    lib/QoreIntMinusEqualsOperatorNode.cpp
    lib/QoreOrEqualsOperatorNode.cpp
    lib/QoreAndEqualsOperatorNode.cpp
    lib/QoreModuloEqualsOperatorNode.cpp
    lib/QoreMultiplyEqualsOperatorNode.cpp
    lib/QoreDivideEqualsOperatorNode.cpp
    lib/QoreXorEqualsOperatorNode.cpp
    lib/QoreShiftLeftEqualsOperatorNode.cpp
    lib/QoreShiftRightEqualsOperatorNode.cpp
    lib/QorePostIncrementOperatorNode.cpp
    lib/QoreIntPostIncrementOperatorNode.cpp
    lib/QorePostDecrementOperatorNode.cpp
    lib/QoreIntPostDecrementOperatorNode.cpp
    lib/QorePreIncrementOperatorNode.cpp
    lib/QoreIntPreIncrementOperatorNode.cpp
    lib/QorePreDecrementOperatorNode.cpp
    lib/QoreIntPreDecrementOperatorNode.cpp
    lib/QoreLogicalLessThanOperatorNode.cpp
    lib/QoreLogicalGreaterThanOperatorNode.cpp
    lib/QoreLogicalLessThanOrEqualsOperatorNode.cpp
    lib/QoreLogicalGreaterThanOrEqualsOperatorNode.cpp
    lib/QoreDivisionOperatorNode.cpp
    lib/QoreMapOperatorNode.cpp
    lib/QoreMapSelectOperatorNode.cpp
    lib/QoreHashMapOperatorNode.cpp
    lib/QoreHashMapSelectOperatorNode.cpp
    lib/QoreFoldlOperatorNode.cpp
    lib/QoreIterateOperatorNode.cpp
    lib/QoreStreamingOperatorNode.cpp
    lib/QoreNullCoalescingOperatorNode.cpp
    lib/QoreValueCoalescingOperatorNode.cpp
    lib/QoreChompOperatorNode.cpp
    lib/QoreTrimOperatorNode.cpp
    lib/QoreSquareBracketsOperatorNode.cpp
    lib/QoreShiftOperatorNode.cpp
    lib/QoreUnshiftOperatorNode.cpp
    lib/QorePopOperatorNode.cpp
    lib/QorePushOperatorNode.cpp
    lib/QoreLogicalAndOperatorNode.cpp
    lib/QoreLogicalOrOperatorNode.cpp
    lib/QoreLogicalComparisonOperatorNode.cpp
    lib/QorePlusOperatorNode.cpp
    lib/QoreMinusOperatorNode.cpp
    lib/QoreMultiplicationOperatorNode.cpp
    lib/QoreBackgroundOperatorNode.cpp
    lib/QoreValue.cpp
    lib/QoreBigIntNode.cpp
    lib/QoreBigFloatNode.cpp
    lib/StreamPipe.cpp
    lib/CompressionTransforms.cpp
    lib/Base64Transforms.cpp
    lib/EncryptionTransforms.cpp
    lib/Transform.cpp
    lib/QorePseudoMethods.cpp
    lib/xxhash.cpp
    lib/QoreBcrypt.cpp
    lib/QorePasswordHash.cpp
    lib/FunctionalOperator.cpp
    lib/FunctionalOperatorInterface.cpp
    lib/QoreQuestionMarkOperatorNode.cpp
    lib/QoreKeysOperatorNode.cpp
    lib/QoreSelectOperatorNode.cpp
    lib/QoreRangeOperatorNode.cpp
    lib/QoreSquareBracketsRangeOperatorNode.cpp
    lib/QoreSerializable.cpp
    lib/UnicodeCharacterIterator.cpp
    lib/QoreEllipsesNode.cpp
    lib/QoreRegexInterface.cpp
    lib/QoreThreadLocalStorage.cpp
)

if (HAVE_SIGNAL_HANDLING)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/QoreSignal.cpp)
endif ()
if (NOT HAVE_GLOB)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/glob.cpp)
endif ()
if (NOT HAVE_INET_NTOP)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/inet_ntop.cpp)
endif ()
if (NOT HAVE_INET_PTON)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/inet_pton.cpp)
endif ()
if (${QORE_BUILD_TYPE_LWR} MATCHES "debug")
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/ql_debug.cpp)
endif ()
if (HAVE_TERMIOS_H)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/QoreTermIOS.cpp)
endif ()
# Non-blocking I/O support for streams (used by HTTP/2 streaming to avoid buffering large responses in memory)
set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC}
    lib/InputStream.cpp
    lib/OutputStream.cpp
)

# Allocation tracking (malloc/free interposer for leak detection)
# Must be a separate compilation unit (not in SCU) because it defines global malloc/free symbols
# Only built when -DENABLE_ALLOC_TRACKING=ON (adds overhead to every malloc/free call)
# NOTE: LIBQORE_QPP_SRC is extended with lib/ql_alloc_tracking.qpp earlier in this file
# (just before the main qore_wrap_qpp_value() call), so that the QPP generator produces
# ql_alloc_tracking.cpp as part of the QPP_GENERATED_FILES target.  Without that hoist,
# the SCU compile fails at include time because no build rule exists for the file.
if (ENABLE_ALLOC_TRACKING AND Backtrace_FOUND)
    set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC} lib/AllocTracking.cpp)
    add_definitions(-DQORE_HAVE_ALLOC_TRACKING)
endif ()

# HTTP/2 support is always enabled (nghttp2 is required)
set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC}
    lib/Http2Session.cpp
)

# QUIC/HTTP/3 support via ngtcp2 + nghttp3
set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC}
    lib/QuicSession.cpp
    lib/QuicSessionTicketCache.cpp
    lib/QuicPollOperations.cpp
)

# WebSocket frame codec (RFC 6455)
set(LIBQORE_CPP_SRC ${LIBQORE_CPP_SRC}
    lib/WebSocketFrameCodec.cpp
    lib/WebSocketStreamFrameState.cpp
)

# get list of header files
file(GLOB LIBQORE_SOURCE_HEADERS "include/qore/*.h" "include/qore/intern/*.h")
set(LIBQORE_SOURCE_HEADERS ${LIBQORE_SOURCE_HEADERS} include/qore/qlist include/qore/safe_dslist include/qore/vector_map include/qore/vector_set)

# prepare libqore target
if (SINGLE_COMPILATION_UNIT)
    # Generate single-compilation-unit.cpp in the build directory to ensure
    # generated parser.cpp and scanner.cpp from the build directory are used
    # instead of any stale files from autotools builds in lib/
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib)
    set(_scu_content
"// Auto-generated wrapper - ensures build directory files are used
#include \"${CMAKE_CURRENT_BINARY_DIR}/parser.cpp\"
#include \"${CMAKE_CURRENT_BINARY_DIR}/scanner.cpp\"
#undef ECHO
#include \"${CMAKE_SOURCE_DIR}/lib/BarewordNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SelfVarrefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/StaticClassVarRefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ReferenceNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/lvalue_ref.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/BackquoteNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ContextrefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ComplexContextrefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ContextRowNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ClassRefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ScopedRefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AbstractQoreNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreStringNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DateTimeNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/qore_date_private.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHashNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBufferNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreColumnarResult.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/BinaryNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNumberNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNullNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNothingNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/VarRefNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/FunctionCallNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/NewComplexTypeNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreParseHashNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreParseListNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreClosureParseNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreClosureNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreImplicitArgumentNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreImplicitElementNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Function.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/GlobalVariableList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/FunctionList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AbstractStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/OnBlockExitStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ExpressionStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ReturnStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/StatementBlock.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ContextStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SummarizeStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/IfStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/WhileStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DoWhileStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ForStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ForEachStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/TryStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreCompletionAnalysis.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ThrowStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AssertStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DebugStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/RethrowStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SwitchStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Variable.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/WeakReferenceNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/WeakHashReferenceNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/WeakListReferenceNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/support.cpp\"
#ifdef HAVE_SIGNAL_HANDLING
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSignal.cpp\"
#endif
#include \"${CMAKE_SOURCE_DIR}/lib/QoreType.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ModuleManager.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePluginRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreException.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ExceptionSink.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreStandardException.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreXSinkException.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreClass.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/TypedHashDecl.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreEnumDecl.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreReflection.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Context.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/FindNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/charset.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/unicode-charmaps.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ThreadClosureVariableStack.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ThreadLocalVariableData.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreProgram.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDataBreakpoint.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreProgramHelper.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ProgramThreadHub.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNamespace.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNet.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreURL.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreFile.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDir.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSocket.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttpBodyCharset.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SocketSyncPoll.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePollCompat.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreEventLoop.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreEventNotifier.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIoUring.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLoggerBridge.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAsyncIoLogger.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreFdStreambuf.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AsyncIoControllerPriv.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttpClientConnectionBase.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttp1ClientConnection.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttp2ClientConnection.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttp3ClientConnection.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttpClientConnectionManagerBase.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/HttpClientEventSink.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/NegotiatingConnectionPollOp.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSandboxManager.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSandboxLimits.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreWatchdog.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSandboxMemory.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DateTime.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLib.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTimeZoneManager.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreString.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreObject.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/RSet.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/RSection.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreListNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreGetOpt.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreFtpClient.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DBI.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ConstantList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreClassList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/HashDeclList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/EnumList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/RuntimeConfig.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/thread.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AbstractThreadResource.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ThreadResourceList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/VRMutex.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/VLock.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRWLock.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/AbstractSmartLock.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SmartMutex.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Datasource.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SqlMutationContext.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/DatasourcePool.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ConnectionPool.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ManagedDatasource.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SQLStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSQLStatement.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ExecArgList.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/CallReferenceNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/NamedScope.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/RWLock.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSSLBase.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSSLCertificate.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSSLPrivateKey.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSocketObject.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/HttpFastRoutes.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/HttpFastRequest.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreCondition.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreModuleCppApi.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreQueue.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreQueueHelper.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegex.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexBase.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexSubst.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTransliteration.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Sequence.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreReferenceCounter.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHTTPClient.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHttpClientObject.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ParseOptionMap.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreParseOptions.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/SystemEnvironment.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreForkHandlers.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreCounter.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLazyShared.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreFuture.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePollOperationValues.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ReferenceArgumentHelper.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/ReferenceHelper.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTypeInfo.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTypeTombstone.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePendingClass.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTypeSpecMatchRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRExprRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDeleteOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRemoveOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSpliceOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreExtractOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreCastOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreKeysOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreUnaryMinusOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreUnaryPlusOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreReadReferenceOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalNotOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDotEvalOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalAbsoluteEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreModuloOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBinaryAndOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBinaryOrOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBinaryXorOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBinaryNotOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreShiftLeftOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreShiftRightOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreExistsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreElementsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreInstanceOfOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreQuestionMarkOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHashObjectDereferenceOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexMatchOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexNMatchOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexExtractOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexSubstOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTransliterationOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAssignmentOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreListAssignmentOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePlusEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntPlusEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMinusEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntMinusEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreOrEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAndEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreModuloEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMultiplyEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDivideEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreXorEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreShiftLeftEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreShiftRightEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePostIncrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntPostIncrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePostDecrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntPostDecrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePreIncrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntPreIncrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePreDecrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIntPreDecrementOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalLessThanOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalGreaterThanOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalLessThanOrEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalGreaterThanOrEqualsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreDivisionOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMapOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMapSelectOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHashMapOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreHashMapSelectOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSelectOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreFoldlOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIterateOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreStreamingOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreNullCoalescingOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreValueCoalescingOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreChompOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTrimOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSquareBracketsOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreShiftOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreUnshiftOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePopOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePushOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalAndOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalOrOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreLogicalComparisonOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePlusOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMinusOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreMultiplicationOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBackgroundOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRangeOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSquareBracketsRangeOperatorNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreValue.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBigIntNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBigFloatNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/FunctionalOperatorInterface.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/FunctionalOperator.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/StreamPipe.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/CompressionTransforms.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Base64Transforms.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/EncryptionTransforms.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/Transform.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreSerializable.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/UnicodeCharacterIterator.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreEllipsesNode.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreRegexInterface.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreThreadLocalStorage.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_thread.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_time.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_lib.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_math.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_type.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_env.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_string.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_pwd.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_misc.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_websocket.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_list.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_crypto.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_object.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_file.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_compression.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_dbi.cpp\"
#include \"${CMAKE_BINARY_DIR}/ql_context.cpp\"
#include \"${CMAKE_BINARY_DIR}/qc_option.cpp\"
#include \"${CMAKE_BINARY_DIR}/qc_errno.cpp\"
#include \"${CMAKE_BINARY_DIR}/qc_qore.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Socket.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ProgramControl.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Program.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_DebugProgram.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Breakpoint.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Expression.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Regex.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_RegexSubst.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_RegexExtract.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ReadOnlyFile.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_File.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Dir.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_GetOpt.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FtpClient.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractQuantifiedIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractBidirectionalIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractQuantifiedBidirectionalIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ListIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ListReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashKeyIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashKeyReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashPairIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashPairReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashListIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HashListReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ListHashIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ListHashReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectKeyIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectKeyReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectPairIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ObjectPairReverseIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractLineIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FileLineIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_DataLineIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_InputStreamLineIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SingleValueIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_RangeIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StringSplitIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StringRegexSplitIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_RegexMatchIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StringCharIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Scanner.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ThreadPool.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractDatasource.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractSQLStatement.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ColumnarResult.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Datasource.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_DatasourcePool.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SqlMutationDeclaration.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractConnectionPool.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SQLStatement.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Queue.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Mutex.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Condition.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_RWLock.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SandboxManager.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HostAttestation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Gate.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Sequence.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Channel.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ChannelIterator.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Counter.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_LazySharedValue.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_LazySharedMap.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Future.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FutureImpl.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Promise.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Semaphore.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AutoSemaphore.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_CancellationScope.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_WaitGroup.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SSLCertificate.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SSLPrivateKey.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SSLTrustStore.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HTTPClient.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AutoLock.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_ThreadCapabilityScope.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AutoGate.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AutoReadLock.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AutoWriteLock.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_TermIOS.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractSmartLock.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_TimeZone.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_TreeMap.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_QoreParseOptions.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractThreadResource.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StreamBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_InputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_BinaryInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StringInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FileInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_EncodingConversionInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_EncodingConversionOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_OutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_BinaryOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StringOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FileOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StreamPipe.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_CallContext.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Digest.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_WebSocketCloseRecord.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_PipeInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_PipeOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StreamWriter.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StreamReader.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_BufferedStreamReader.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Transform.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_TransformInputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_TransformOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StdoutOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_StderrOutputStream.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Serializable.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SandboxSerializable.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractPollableIoObject.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractPollableIoObjectBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SendRateMonitor.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SocketPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_SocketPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FilePollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_DelegatingPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FtpControlPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FtpDataPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AbstractHttpPollConnection.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpClientConnectionBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpClientConnectionManagerBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpIdlePollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpKeepAlivePollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FastCell.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_FastResponseSlot.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpFastRoutes.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpAcceptPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Http2PollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpWebSocketPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_WebSocketClientPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_PollPipeline.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Http1ClientPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Http3ClientPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Http3ServerPollOperation.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_Http2ClientPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpClientPingPollOperationBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_HttpClientConnection.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_EventNotifier.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_EventLoop.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_LoggerInterfaceBase.cpp\"
#include \"${CMAKE_BINARY_DIR}/QC_AsyncIoController.cpp\"

#include \"${CMAKE_SOURCE_DIR}/lib/QorePseudoMethods.cpp\"

#include \"${CMAKE_SOURCE_DIR}/lib/xxhash.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreBcrypt.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QorePasswordHash.cpp\"

#ifndef HAVE_GLOB
#include \"${CMAKE_SOURCE_DIR}/lib/glob.cpp\"
#endif
#ifndef HAVE_INET_NTOP
#include \"${CMAKE_SOURCE_DIR}/lib/inet_ntop.cpp\"
#endif
#ifndef HAVE_INET_PTON
#include \"${CMAKE_SOURCE_DIR}/lib/inet_pton.cpp\"
#endif
#ifdef DEBUG
#include \"${CMAKE_SOURCE_DIR}/lib/ql_debug.cpp\"
#endif
// Non-blocking I/O support for streams
#include \"${CMAKE_SOURCE_DIR}/lib/InputStream.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/OutputStream.cpp\"
// HTTP/2 support is always enabled (nghttp2 is required)
#include \"${CMAKE_SOURCE_DIR}/lib/Http2Session.cpp\"
// QUIC/HTTP/3 support via ngtcp2 + nghttp3
#include \"${CMAKE_SOURCE_DIR}/lib/QuicSession.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QuicSessionTicketCache.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QuicPollOperations.cpp\"
// JIT/IR/AOT compilation support
#include \"${CMAKE_SOURCE_DIR}/lib/QoreJIT.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/JITRuntime.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRIntrinsic.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRBuilder.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRAnalysis.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreParseContext.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRLowering.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRToLLVM.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRFrameCheck.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRVerifier.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOT.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTBatchMemory.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTRuntime.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTBinary.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTInstRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTExprRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTExprSlotRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreAOTExprNodeRegistry.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreIRPrinter.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/QoreTermIOS.cpp\"
// WebSocket frame codec (RFC 6455)
#include \"${CMAKE_SOURCE_DIR}/lib/WebSocketFrameCodec.cpp\"
#include \"${CMAKE_SOURCE_DIR}/lib/WebSocketStreamFrameState.cpp\"
")
    # Conditionally add alloc tracking QPP to the SCU (the QPP-generated C++ is safe for SCU;
    # only AllocTracking.cpp with its global malloc/free symbols must be compiled separately)
    if (ENABLE_ALLOC_TRACKING AND Backtrace_FOUND)
        string(APPEND _scu_content
            "#include \"${CMAKE_BINARY_DIR}/ql_alloc_tracking.cpp\"\n")
    endif ()

    # Emit the SCU wrapper mtime-stably: write the assembled content to a
    # staging file, then configure_file ... COPYONLY copies it to the real
    # path only when the content actually differs.  A plain file(WRITE)
    # rewrites the file (and bumps its mtime) on every cmake run, which
    # forces a full libqore recompile + relink on every reconfigure.  On
    # macOS APFS/Tart that spurious relink runs concurrently (make -j) with
    # the qcc/qore/binary-module links that consume libqore, and ld fails
    # with "can't write output file" (job 175756).  Keeping the mtime stable
    # means a reconfigure (e.g. the post-module-install AOT re-probe) does
    # not relink libqore at all.
    if (SINGLE_COMPILATION_UNIT_CHUNKS GREATER 1)
        # several unity chunks instead of the one wrapper (qore-test-base image builds, where the single unit
        # compiles on one core for many minutes); the chunk assignment rule is in cmake/QoreScuChunks.cmake
        include(cmake/QoreScuChunks.cmake)
        # a change of the cost table changes the assignment, so it must trigger a reconfigure
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/cmake/scu-chunk-costs.txt)
        qore_scu_split_chunks("${_scu_content}" ${SINGLE_COMPILATION_UNIT_CHUNKS}
            ${CMAKE_SOURCE_DIR}/cmake/scu-chunk-costs.txt
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-chunk LIBQORE_SCU_SRC LIBQORE_SCU_ISOLATED_SRC)
        # a stale single wrapper or split from an earlier configure must not be picked up by anything
        file(GLOB _scu_old ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-call-path.cpp*
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-rest.cpp*
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-debug.cpp*)
        if (_scu_old)
            file(REMOVE ${_scu_old})
        endif ()
    elseif (SINGLE_COMPILATION_UNIT_SPLIT)
        # compile the split units one after the other (see below and cmake/QoreScuChunks.cmake)
        include(cmake/QoreScuChunks.cmake)
        qore_scu_split_call_path("${_scu_content}" ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-
            LIBQORE_SCU_SRC)
        # the single wrapper and the chunks of an earlier configure must not be picked up by anything
        file(GLOB _scu_old ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-chunk*)
        if (_scu_old)
            file(REMOVE ${_scu_old})
        endif ()
    else ()
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp.in
            "${_scu_content}")
        configure_file(
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp.in
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp
            COPYONLY)
        set(LIBQORE_SCU_SRC ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit.cpp)
        # chunk and split files of an earlier configure of this build directory are not used any more
        file(GLOB _scu_old_chunks ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-chunk*
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-call-path.cpp*
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-rest.cpp*
            ${CMAKE_CURRENT_BINARY_DIR}/lib/single-compilation-unit-debug.cpp*)
        if (_scu_old_chunks)
            file(REMOVE ${_scu_old_chunks})
        endif ()
    endif ()
    unset(_scu_content)
    # Files that must be compiled separately from the SCU:
    # - qore-main.cpp: includes platform dynamic-loader headers such as
    #   <link.h> that define ELF macros conflicting with LLVM headers in the SCU
    # - QoreModuleIsolation.cpp: includes <link.h>, for the same reason (qore#8402)
    # - qore_git_revision.cpp: so git hash changes only recompile this tiny file
    # - qore_aot_runtime_identity.cpp: so AOT runtime identity changes only recompile this tiny file
    # - AllocTracking.cpp: defines global malloc/free symbols
    # - JITRuntimeGivenArgs.cpp, QoreIRInterpreterGivenArgs.cpp: the code of the calls that give the references of
    #   their temporary arguments to the callee (issue #5882); in the SCU, it would change how the compiler inlines
    #   the helpers that the code of the calls that give nothing uses, and so that code
    # - QoreIRTakeOver.cpp, QoreClassGivenArgs.cpp, JITRuntimeTakeOver.cpp: the analysis of the parameters that take
    #   their arguments over, and the calls with the arguments given to them of the code that a member holds and of
    #   the callees that the JIT runtime finds at run time (issue #5958), for the same reason
    # - QoreIRToLLVMOwnedEntries.cpp: the copies of the AOT fast entries that take their arguments over (issue
    #   #6105), compiled with hidden visibility (below), so that the LLVM templates that it instantiates are not
    #   exported
    # - QoreAOTStringRuntime.cpp: the AOT calls of the canonical <string>::split() and trim() builtins without an
    #   argument list (issue #5578); in the SCU, it would change how the compiler inlines the call helpers that it
    #   shares with the other calls, and so their code
    # - QorePseudoNoArgsCalls.cpp: the calls of the builtin pseudo-methods without arguments that need no
    #   CodeEvaluationHelper (qore#7936), for the same reason
    # - QoreIRInterpreter.cpp: compiled with -fsemantic-interposition, while the rest of libqore is compiled with
    #   -fno-semantic-interposition (qore#7936, see the symbol binding below and design/libqore-symbol-binding.md)
    set(LIBQORE_EXTRA_SRC lib/qore-main.cpp lib/QoreModuleIsolation.cpp lib/qore_git_revision.cpp lib/qore_aot_runtime_identity.cpp
        lib/JITRuntimeGivenArgs.cpp lib/QoreIRInterpreterGivenArgs.cpp lib/QoreIRTakeOver.cpp
        lib/QoreClassGivenArgs.cpp lib/JITRuntimeTakeOver.cpp lib/QoreIRToLLVMOwnedEntries.cpp
        lib/QoreAOTStringRuntime.cpp lib/QorePseudoNoArgsCalls.cpp lib/QoreIRInterpreter.cpp)
    if (SINGLE_COMPILATION_UNIT_CHUNKS GREATER 1)
        # sources that cannot share a translation unit with the LLVM users (see cmake/QoreScuChunks.cmake)
        list(APPEND LIBQORE_EXTRA_SRC ${LIBQORE_SCU_ISOLATED_SRC})
    endif ()
    if (ENABLE_ALLOC_TRACKING AND Backtrace_FOUND)
        list(APPEND LIBQORE_EXTRA_SRC lib/AllocTracking.cpp)
    endif ()

    # Make the single-compilation-unit object explicitly depend on every file it
    # #includes (hand-written lib/*.cpp, the bison/flex parser.cpp/scanner.cpp,
    # and the qpp-generated build/*.cpp).  CMake's compiler-depfile tracking does
    # cover these, but only once the SCU has been compiled at least once to
    # populate the dependency database: in a fresh or just-reconfigured build
    # tree (or when the .o predates the dependency capture) a change to a
    # #included .cpp/.qpp can be silently missed for one build cycle, producing a
    # stale libqore.  Deriving the dependency list from the generated SCU's own
    # #include lines keeps it exactly in sync with what is actually compiled and
    # forces a recompile whenever any member changes (or a .qpp -> .cpp is
    # regenerated by qpp).
    foreach (_scu_file ${LIBQORE_SCU_SRC})
        file(STRINGS ${_scu_file} _scu_include_lines REGEX "^#include \"")
        set(_scu_object_deps "")
        foreach (_scu_line ${_scu_include_lines})
            string(REGEX REPLACE "^#include \"([^\"]+)\".*$" "\\1" _scu_inc "${_scu_line}")
            if (_scu_inc AND NOT _scu_inc STREQUAL _scu_line)
                list(APPEND _scu_object_deps "${_scu_inc}")
            endif ()
        endforeach ()
        list(REMOVE_DUPLICATES _scu_object_deps)
        set_source_files_properties(${_scu_file} PROPERTIES OBJECT_DEPENDS "${_scu_object_deps}")
    endforeach ()
    if (SINGLE_COMPILATION_UNIT_SPLIT)
        # Keep the large objects serialized by default, including the Debug-only unit (qore#7780, #9850).
        qore_scu_compile_after(libqore ${LIBQORE_SCU_SRC})
    endif ()

    add_library(libqore SHARED ${LIBQORE_SCU_SRC} ${LIBQORE_EXTRA_SRC} ${LIBQORE_SOURCE_HEADERS})
else (SINGLE_COMPILATION_UNIT)
    add_library(libqore SHARED ${LIBQORE_QPP_CPP_SRC} ${LIBQORE_CPP_SRC} ${LIBQORE_ASM_SRC} ${LIBQORE_SOURCE_HEADERS})
endif (SINGLE_COMPILATION_UNIT)
# an edit made while a libqore object compiles must not be lost (issue #6951)
qore_compile_race_guard(libqore)
# the copies of the AOT fast entries that take their arguments over (issue #6105): the LLVM templates that the copy
# instantiates are not exported from libqore
if (NOT MSVC)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/lib/QoreIRToLLVMOwnedEntries.cpp
        PROPERTIES COMPILE_OPTIONS "-fvisibility=hidden;-fvisibility-inlines-hidden")
endif ()

add_dependencies(QPP_GENERATED_FILES qpp)
add_dependencies(libqore QPP_GENERATED_FILES BISON_GENERATED_FILES FLEX_GENERATED_FILES UpdateGitRevision qore-aot-runtime-identity CHECK_GRAMMAR_CONFLICTS)

target_compile_definitions(libqore PUBLIC _QORE_LIB_INTERN HAVE_UNIX_CONFIG_H)
# defined only when libqore itself is compiled, not for the code that uses it (see DLLEXPORT_BOUND, #7006)
target_compile_definitions(libqore PRIVATE QORE_BUILDING_LIBQORE)
if (APPLE)
    # Required to expose IPV6_PKTINFO and struct in6_pktinfo in <netinet/in.h>
    # on macOS/Darwin.  Must be a global define so it takes effect before the
    # first inclusion of <netinet/in.h> (critical for single-compilation-unit).
    target_compile_definitions(libqore PRIVATE __APPLE_USE_RFC_3542)
    # SecStaticCodeCheckValidity(), used by the opt-in module-file integrity check
    # (QORE_VERIFY_MODULE_SIGNATURES): macOS kills a process that maps a damaged
    # module rather than letting dlopen() fail, so the loader can offer to check first
    find_library(SECURITY_FRAMEWORK Security REQUIRED)
    find_library(CORE_FOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(libqore PRIVATE ${SECURITY_FRAMEWORK} ${CORE_FOUNDATION_FRAMEWORK})
endif()
target_compile_definitions(libqore PRIVATE MODULE_DIR="${MODULE_DIR}")
target_compile_definitions(libqore PRIVATE MODULE_VER_DIR="${MODULE_VER_DIR}")
target_compile_definitions(libqore PRIVATE USER_MODULE_DIR="${USER_MODULE_DIR}")
target_compile_definitions(libqore PRIVATE USER_MODULE_VER_DIR="${USER_MODULE_VER_DIR}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_PREFIX="${CMAKE_INSTALL_PREFIX}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_MARKER_NAME="${QORE_INSTALL_MARKER_NAME}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_LIBDIR="${QORE_INSTALL_LIBDIR}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_MODULE_DIR="${QORE_INSTALL_MODULE_DIR}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_MODULE_VER_DIR="${QORE_INSTALL_MODULE_VER_DIR}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_USER_MODULE_DIR="${QORE_INSTALL_USER_MODULE_DIR}")
target_compile_definitions(libqore PRIVATE QORE_INSTALL_USER_MODULE_VER_DIR="${QORE_INSTALL_USER_MODULE_VER_DIR}")
option(ENABLE_ASYNC_IO_TRACE "Enable async I/O controller trace instrumentation" OFF)
if (ENABLE_ASYNC_IO_TRACE)
    target_compile_definitions(libqore PRIVATE DEBUG_ASYNC_IO)
    message(STATUS "Async I/O trace instrumentation enabled (set QORE_ASYNC_IO_TRACE=1 at runtime)")
endif ()
if (WIN32 OR MINGW OR MSYS)
    target_compile_definitions(libqore PUBLIC BUILDING_DLL)
endif (WIN32 OR MINGW OR MSYS)

# Include CMAKE_BINARY_DIR first so QPP-generated files take precedence over autotools-generated ones
target_include_directories(libqore PUBLIC ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/include ${BZIP2_INCLUDE_DIR} ${ICONV_INCLUDE_DIR} ${MPFR_INCLUDE_DIRS} ${GMP_INCLUDE_DIRS} ${LIBQORE_OPTIONAL_INCLUDE_DIRS} ${OPENSSL_INCLUDE_DIR} ${PCRE2_INCLUDE_DIRS} ${ZLIB_INCLUDE_DIRS} ${LLVM_INCLUDE_DIRS})

# gives an in-tree module that is not linked with libqore (its libqore symbols are resolved when it is loaded) the
# include directories of libqore's public headers, which a target inherits only by linking libqore: the directories of
# the libraries that Qore found, wherever they are (<qore/QoreSocket.h> includes <openssl/ssl.h>, for example, which is
# not in a default include path with a MacPorts or Homebrew OpenSSL; qore#8642); only the include directories, not
# libqore's other usage requirements, such as its compile definitions; the target's own include directories, set
# before, come first
function(qore_add_libqore_include_dirs _target)
    target_include_directories(${_target} PRIVATE $<TARGET_PROPERTY:libqore,INTERFACE_INCLUDE_DIRECTORIES>)
endfunction()

# the scan of the executable for copy relocations (lib/QoreModuleIsolation.cpp) declines isolation on an architecture
# whose copy relocation type it does not know; that case is compiled here as well on Linux, so that it keeps building
# where it cannot be built natively (qore#8402)
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(qore-module-isolation-unlisted-arch-check OBJECT lib/QoreModuleIsolation.cpp)
    target_compile_definitions(qore-module-isolation-unlisted-arch-check PRIVATE QORE_ISO_UNLISTED_ARCH_CHECK
        $<TARGET_PROPERTY:libqore,COMPILE_DEFINITIONS>)
    target_include_directories(qore-module-isolation-unlisted-arch-check PRIVATE
        $<TARGET_PROPERTY:libqore,INCLUDE_DIRECTORIES>)
    target_compile_options(qore-module-isolation-unlisted-arch-check PRIVATE
        $<TARGET_PROPERTY:libqore,COMPILE_OPTIONS>)
    add_dependencies(qore-module-isolation-unlisted-arch-check libqore)
endif ()

set(QORE_LIBS ${BZIP2_LIBRARIES} ${CMAKE_DL_LIBS} ${CMAKE_THREAD_LIBS_INIT} ${ICONV_LIBRARY} ${LIBQORE_LIBS} ${LIBQORE_OPTIONAL_LIBS} ${MPFR_LIBRARIES} ${GMP_LIBRARIES} ${OPENSSL_LIBRARIES} ${PCRE2_LDFLAGS} ${ZLIB_LIBRARIES})

# every shared library linked into libqore that uses OpenSSL must use the OpenSSL that Qore found
include("${CMAKE_SOURCE_DIR}/cmake/QoreCheckSslConsumers.cmake")
qore_check_ssl_consumers(${QORE_LIBS})
string(REPLACE ";" " " CMAKE_LDFLAGS "${QORE_LIBS}")
string(STRIP "${CMAKE_LDFLAGS}" CMAKE_LDFLAGS)
string(STRIP "${CMAKE_CXX_FLAGS}" CMAKE_CXX_FLAGS)
target_link_libraries(libqore PRIVATE ${QORE_LIBS})

# link jemalloc ahead of everything else and with --whole-archive, so that libqore exports the complete allocator
# API (malloc/free/realloc/posix_memalign/...) and not just the members that satisfy its own undefined symbols;
# a partially-exported allocator would let some allocations reach musl's malloc while their frees reach
# jemalloc's.  The C++ operators are deliberately not part of that set (--disable-cxx above): exporting them is
# what splits the allocator when libqore is dlopen()ed rather than linked
if (QORE_JEMALLOC_LIBRARY)
    add_dependencies(libqore jemalloc_ext)
    set_property(TARGET libqore APPEND_STRING PROPERTY LINK_FLAGS
        " -Wl,--whole-archive ${QORE_JEMALLOC_LIBRARY} -Wl,--no-whole-archive")
    # the archive is named only in the link flags, which make no dependency: without this, a jemalloc that is rebuilt
    # (a change of its configure arguments, qore#9058) does not relink libqore (the archive is the byproduct of
    # jemalloc_ext, so it exists when the link is checked)
    set_property(TARGET libqore APPEND PROPERTY LINK_DEPENDS ${QORE_JEMALLOC_LIBRARY})
endif()

# Link LLVM libraries by explicit library path when available so installed
# binaries do not inherit LLVM development directories in their RUNPATH.
# Otherwise fall back to the imported LLVM target.
# The dataframe codegen callbacks use LLVM objects owned by libqore. Resolve the
# shared library once, before any module's dependencies can change LLVM variables.
if(LLVM_LIBS)
    set(QORE_PLUGIN_LLVM_LIBRARY ${LLVM_LIBS})
elseif(TARGET LLVM::LLVM)
    set(QORE_PLUGIN_LLVM_LIBRARY LLVM::LLVM)
else()
    message(FATAL_ERROR "No LLVM library for libqore and its codegen plugins")
endif()
foreach(_llvm_lib IN LISTS QORE_PLUGIN_LLVM_LIBRARY)
    set(_llvm_type "")
    if(TARGET "${_llvm_lib}")
        get_target_property(_llvm_type "${_llvm_lib}" TYPE)
    endif()
    if(_llvm_lib MATCHES "[.]a$" OR _llvm_type STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "libqore and its codegen plugins require shared LLVM: ${_llvm_lib}")
    endif()
endforeach()
set(QORE_PLUGIN_LLVM_DEFINITIONS
    QORE_BUILD_LLVM_MAJOR=${LLVM_VERSION_MAJOR}
    QORE_BUILD_LLVM_MINOR=${LLVM_VERSION_MINOR}
    QORE_BUILD_LLVM_PATCH=${LLVM_VERSION_PATCH})
target_compile_definitions(libqore PRIVATE ${QORE_PLUGIN_LLVM_DEFINITIONS})
target_link_libraries(libqore PUBLIC ${QORE_PLUGIN_LLVM_LIBRARY})

# Generate the AOT link configuration (aot-link.conf) so an installed qore can
# reproduce the build-time link recipe when AOT-compiling .qmod modules and
# (with --static) standalone native executables, without access to the CMake
# build tree.  The reader lives in lib/QoreAOT.cpp (loadAOTLinkConfig()).
#
# macOS note: CMAKE_CXX_COMPILER is the Xcode toolchain clang++ invoked by full
# path, which (unlike the /usr/bin shim) does NOT auto-inject an SDK sysroot, so
# libc++ is not found at link time without -isysroot.  We therefore pass it, but
# point at the UNVERSIONED .../SDKs/MacOSX.sdk symlink rather than the concrete
# versioned CMAKE_OSX_SYSROOT, so the conf does not go stale (and break every AOT
# link) when the SDK is later upgraded or removed.
#
include(cmake/QoreAOTLinkConfig.cmake)

# Dynamic link (.qmod): minimal extra libs beyond -lqore; libqore pulls in its
# own transitive dependencies at load time.
qore_aot_link_arguments(_QORE_AOT_DYN_LIBS ${CMAKE_DL_LIBS} ${CMAKE_THREAD_LIBS_INIT})

# Static link (--static executable): all of libqore's transitive dependencies,
# since there is no shared libqore to pull them in.  Include the LLVM library
# directory as a search path when known (LLVM libs may live off the default path).
set(_QORE_AOT_LLVM_LDIR)
foreach(_qore_llvm_dir IN LISTS LLVM_LIBRARY_DIRS)
    list(APPEND _QORE_AOT_LLVM_LDIR "-L${_qore_llvm_dir}")
endforeach()
qore_aot_link_arguments(_QORE_AOT_STATIC_LIBS ${QORE_LIBS} ${_QORE_AOT_LLVM_LDIR} ${LLVM_LIBS})
if (APPLE)
    # A static runtime also needs the frameworks linked privately by shared libqore.
    list(APPEND _QORE_AOT_STATIC_LIBS -framework Security -framework CoreFoundation)
endif()

# On macOS, supply the SDK sysroot (unversioned symlink, see note above) so the
# full-path toolchain clang++ can find libc++/system libraries when linking AOT
# output.  Prepended to both link recipes; harmless/empty on non-Apple platforms.
set(_QORE_AOT_SYSROOT)
if(APPLE AND CMAKE_OSX_SYSROOT)
    get_filename_component(_qore_sdk_dir "${CMAKE_OSX_SYSROOT}" DIRECTORY)
    if(_qore_sdk_dir AND EXISTS "${_qore_sdk_dir}/MacOSX.sdk")
        set(_QORE_AOT_SYSROOT -isysroot "${_qore_sdk_dir}/MacOSX.sdk")
    else()
        set(_QORE_AOT_SYSROOT -isysroot "${CMAKE_OSX_SYSROOT}")
    endif()
    list(PREPEND _QORE_AOT_DYN_LIBS ${_QORE_AOT_SYSROOT})
    list(PREPEND _QORE_AOT_STATIC_LIBS ${_QORE_AOT_SYSROOT})
endif()

# An executable linked with a sanitizer build of libqore is linked with the same sanitizer: its runtime has to be part
# of the main executable, or it is not initialized when libqore starts its threads.  ADDRESS_SANITIZER adds its flag
# to libqore only, so it is added here explicitly.
string(TOUPPER "${CMAKE_BUILD_TYPE}" _QORE_AOT_BUILD_TYPE_UPPER)
string(REGEX MATCHALL "-fsanitize=[^ ]+" _QORE_AOT_SANITIZE_FLAGS
    "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_QORE_AOT_BUILD_TYPE_UPPER}}")
if (ADDRESS_SANITIZER)
    list(APPEND _QORE_AOT_SANITIZE_FLAGS "-fsanitize=address")
endif()
if (_QORE_AOT_SANITIZE_FLAGS)
    list(REMOVE_DUPLICATES _QORE_AOT_SANITIZE_FLAGS)
endif()
string(JOIN " " _QORE_AOT_SANITIZE_FLAGS ${_QORE_AOT_SANITIZE_FLAGS})

set(_QORE_AOT_EMIT_RPATH 1)
if(CMAKE_SKIP_RPATH OR CMAKE_SKIP_INSTALL_RPATH)
    set(_QORE_AOT_EMIT_RPATH 0)
endif()
if(APPLE AND _QORE_AOT_EMIT_RPATH)
    # A static Qore executable can still load shared LLVM from an @rpath install name.
    set(_qore_aot_llvm_rpaths)
    foreach(_lib IN LISTS LLVM_LIBS)
        if(TARGET "${_lib}")
            get_target_property(_type "${_lib}" TYPE)
            if(_type STREQUAL "SHARED_LIBRARY" OR _type STREQUAL "UNKNOWN_LIBRARY")
                list(APPEND _qore_aot_llvm_rpaths "$<TARGET_FILE_DIR:${_lib}>")
            endif()
        elseif(IS_ABSOLUTE "${_lib}" AND _lib MATCHES "[.]dylib$")
            get_filename_component(_dir "${_lib}" DIRECTORY)
            list(APPEND _qore_aot_llvm_rpaths "${_dir}")
        elseif(NOT IS_ABSOLUTE "${_lib}")
            list(APPEND _qore_aot_llvm_rpaths ${LLVM_LIBRARY_DIRS})
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _qore_aot_llvm_rpaths)
    foreach(_dir IN LISTS _qore_aot_llvm_rpaths)
        list(APPEND _QORE_AOT_STATIC_LIBS -Xlinker -rpath -Xlinker "${_dir}")
    endforeach()
endif()

string(CONCAT _QORE_AOT_CONFIG_BASE
"# Qore AOT link configuration - generated by CMake, do not edit\n"
"cxx=${CMAKE_CXX_COMPILER}\n"
"libdir=${CMAKE_INSTALL_FULL_LIBDIR}\n"
"sanitize_flags=${_QORE_AOT_SANITIZE_FLAGS}\n"
"emit_rpath=${_QORE_AOT_EMIT_RPATH}\n"
)
qore_generate_aot_link_config("${CMAKE_BINARY_DIR}/aot-link.conf" "${_QORE_AOT_CONFIG_BASE}"
    "${_QORE_AOT_DYN_LIBS}" "${_QORE_AOT_STATIC_LIBS}")
# installed by a script that names the library directory of the install-time prefix in the file (qore#7849)
install(CODE "set(QORE_AOT_LINK_CONF_SOURCE \"${CMAKE_BINARY_DIR}/aot-link.conf\")
set(QORE_AOT_LINK_CONF_LIBDIR \"${CMAKE_INSTALL_LIBDIR}\")")
install(SCRIPT cmake/QoreInstallAOTLinkConfig.cmake)

if (WIN32 OR MINGW OR MSYS)
    target_link_libraries(libqore ${WINSOCKET_LIBRARIES})
endif (WIN32 OR MINGW OR MSYS)

set_target_properties(libqore PROPERTIES OUTPUT_NAME qore)
if (APPLE)
    set_target_properties(libqore PROPERTIES VERSION ${QORE_LIBQORE_SOVERSION})
    set_target_properties(libqore PROPERTIES SOVERSION ${QORE_LIBQORE_SOVERSION})
    # Keep libqore's install name consistent between build and install to avoid dyld loading duplicates.
    set_target_properties(libqore PROPERTIES INSTALL_NAME_DIR "@rpath")
else (APPLE)
    set_target_properties(libqore PROPERTIES VERSION ${QORE_LIBQORE_SOVERSION}.0.0)
    set_target_properties(libqore PROPERTIES SOVERSION ${QORE_LIBQORE_SOVERSION})
endif (APPLE)

if (ADDRESS_SANITIZER)
    target_compile_options(libqore PRIVATE -fno-omit-frame-pointer -fsanitize=address)
    target_link_options(libqore PRIVATE -fno-omit-frame-pointer -fsanitize=address)
endif()

# the TLS descriptors of libqore's own code (QORE_TLS_DESCRIPTORS_USED, decided before the jemalloc build above)
if (QORE_TLS_DESCRIPTORS_USED)
    target_compile_options(libqore PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-mtls-dialect=gnu2>)
endif()

# libqore's own calls of its exported functions bind to its own definitions (qore#7936).  A function of a shared
# library with default visibility can be replaced by another definition at run time (symbol interposition), so every
# call that libqore makes to one of its own exported out-of-line functions went through the PLT: thousands of calls
# (QoreValue constructors, AbstractQoreNode::deref(), QoreValue::discard(), getProgram(), ...).  -Bsymbolic-functions
# makes the linker bind them to libqore's own definitions, so that they are direct calls; a function of libqore can
# then no longer be interposed for libqore's own callers (other code still calls the exported definitions).
# -fno-semantic-interposition lets the compiler also inline them, which it may not do while they can be interposed;
# it is used only with -Bsymbolic-functions, which already binds the calls that it would inline.  Both are target
# options of libqore, not part of CMAKE_CXX_FLAGS, so they do not change the AOT identity.  ELF only: on Mach-O, the
# static linker binds a library's references to its own symbols already (unless it is linked with -interposable), and
# Windows exports differently; see design/libqore-symbol-binding.md
#
# lib/QoreIRInterpreter.cpp keeps -fsemantic-interposition, in a translation unit of its own: inlining the small
# exported functions into QoreIRInterpreter::execute() makes its frame, which every level of a recursion of IR code
# pays, about 770 bytes larger, far over its budget (tools/stack-usage-budgets.txt).  The file is compiled outside the
# single compilation unit in every build, with or without these options, so that with GCC its frame is the same in all
# of them; Clang, which by default already inlines exported functions that it may interpose, inlines less in this file
# with -fsemantic-interposition than in a build without these options, which leaves it its default
OPTION(QORE_DISABLE_SYMBOLIC_FUNCTIONS "let libqore's own calls of its exported functions be interposed" OFF)
if (NOT QORE_DISABLE_SYMBOLIC_FUNCTIONS AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
        AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    set(CMAKE_REQUIRED_LINK_OPTIONS -shared -Wl,-Bsymbolic-functions)
    check_cxx_source_compiles("int qore_symbolic_check() { return 0; }" QORE_HAVE_BSYMBOLIC_FUNCTIONS)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    # not with jemalloc linked in (musl, see above): libqore exports its malloc() and free(), and when it is loaded with
    # dlopen() the process keeps musl's allocator, which libqore's own calls must use too, so that memory that one
    # allocates and the other frees (strdup(), realpath()) stays in one allocator; -Bsymbolic-functions would bind
    # libqore's calls to its own jemalloc
    set(_qore_bsymbolic_used 0)
    if (QORE_HAVE_BSYMBOLIC_FUNCTIONS AND NOT QORE_JEMALLOC_LIBRARY)
        target_link_options(libqore PRIVATE -Wl,-Bsymbolic-functions)
        set(_qore_bsymbolic_used 1)
    endif()
    set(_qore_no_semantic_interposition_used 0)
    if (_qore_bsymbolic_used)
        check_cxx_compiler_flag(-fno-semantic-interposition QORE_HAVE_NO_SEMANTIC_INTERPOSITION)
        check_cxx_compiler_flag(-fsemantic-interposition QORE_HAVE_SEMANTIC_INTERPOSITION)
        if (QORE_HAVE_NO_SEMANTIC_INTERPOSITION AND QORE_HAVE_SEMANTIC_INTERPOSITION)
            target_compile_options(libqore PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-semantic-interposition>)
            # after the target's options on its command line, so it wins
            set_source_files_properties(lib/QoreIRInterpreter.cpp PROPERTIES COMPILE_OPTIONS -fsemantic-interposition)
            set(_qore_no_semantic_interposition_used 1)
        endif()
    endif()
    message(STATUS "libqore symbol binding: -Bsymbolic-functions: ${_qore_bsymbolic_used}")
    message(STATUS "libqore symbol binding: -fno-semantic-interposition: ${_qore_no_semantic_interposition_used}")
endif()

# warnings about code that nothing uses: libqore and qcc were compiled without any warning flag, so static functions
# that nothing calls were never reported (ten were found by a manual sweep, qore#6163); a static function whose only
# caller is itself is still not reported by the compilers, only by a sweep
set(QORE_UNUSED_WARNING_FLAGS "-Wunused-function -Wunused-variable -Wunused-but-set-variable" CACHE STRING
    "warnings about unused code enabled for libqore and qcc (gcc and clang; empty to disable)")
set(QORE_UNUSED_WARNINGS_ENABLED FALSE)
if (QORE_UNUSED_WARNING_FLAGS AND (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang"))
    separate_arguments(_qore_unused_flags UNIX_COMMAND "${QORE_UNUSED_WARNING_FLAGS}")
    target_compile_options(libqore PRIVATE ${_qore_unused_flags})
    set(QORE_UNUSED_WARNINGS_ENABLED TRUE)
endif()

# Fail the build on missing returns in non-void C++ functions (including typed/auto qpp bodies; qore#9319)
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(libqore PRIVATE -Werror=return-type)
endif()

# What decides the frame sizes of libqore besides its code (issue #5852), as get_qore_library_info() reports it and
# tools/check-stack-usage.py checks it: the build type and its flags (a multi-config generator chooses the
# configuration at build time, so it has none here), the target triple, which names the C library
# (x86_64-linux-gnu, x86_64-alpine-linux-musl), and link-time optimization
get_property(_qore_lib_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if (_qore_lib_multi_config)
    set(QORE_LIB_BUILD_TYPE_VALUE "multi-config")
    set(_qore_lib_build_type_flags "")
else()
    set(QORE_LIB_BUILD_TYPE_VALUE "${CMAKE_BUILD_TYPE}")
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _qore_lib_build_type_upper)
    set(_qore_lib_build_type_flags "${CMAKE_CXX_FLAGS_${_qore_lib_build_type_upper}}")
endif()
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -dumpmachine OUTPUT_VARIABLE QORE_LIB_TARGET_VALUE
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
# link-time optimization is enabled for all configurations or for the build type (INTERPROCEDURAL_OPTIMIZATION_<CONFIG>,
# initialized from CMAKE_INTERPROCEDURAL_OPTIMIZATION_<CONFIG>)
get_target_property(_qore_lib_ipo libqore INTERPROCEDURAL_OPTIMIZATION)
if (NOT _qore_lib_multi_config AND _qore_lib_build_type_upper)
    # the property of the configuration, if it is set, decides for that configuration (ON or OFF)
    get_target_property(_qore_lib_ipo_config libqore INTERPROCEDURAL_OPTIMIZATION_${_qore_lib_build_type_upper})
    if (NOT _qore_lib_ipo_config STREQUAL "_qore_lib_ipo_config-NOTFOUND")
        set(_qore_lib_ipo "${_qore_lib_ipo_config}")
    endif()
endif()
if (_qore_lib_ipo)
    set(QORE_LIB_IPO_VALUE 1)
else()
    set(QORE_LIB_IPO_VALUE 0)
endif()

# The frame sizes of libqore's functions for tools/check-stack-usage.py, which checks the per-call path of interpreted
# code against tools/stack-usage-budgets.txt (issue #5852): -fstack-usage writes a .su file next to each object and
# does not change the generated code.  It is a target option, not part of CMAKE_CXX_FLAGS, so it does not change the
# AOT identity (qcc-format-config.txt).
if (QORE_STACK_USAGE_REPORT)
    if (NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        message(FATAL_ERROR "QORE_STACK_USAGE_REPORT needs a compiler with -fstack-usage (GCC or Clang), not "
            "${CMAKE_CXX_COMPILER_ID}")
    endif()
    target_compile_options(libqore PRIVATE -fstack-usage)
    # the hardening macros that the compiler driver predefines with these flags (stack protector, fortification,
    # control-flow protection, libstdc++ assertions): distributions' compilers enable different ones by default
    separate_arguments(_qore_stack_usage_flags UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${_qore_lib_build_type_flags}")
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} ${_qore_stack_usage_flags} -dM -E -x c++ /dev/null
        OUTPUT_VARIABLE _qore_stack_usage_macros ERROR_QUIET)
    string(REGEX MATCHALL "#define (_FORTIFY_SOURCE|__SSP__|__SSP_STRONG__|__SSP_ALL__|__SSP_EXPLICIT__|__CET__|_GLIBCXX_ASSERTIONS) [^\n]*"
        _qore_stack_usage_macros "${_qore_stack_usage_macros}")
    list(SORT _qore_stack_usage_macros)
    string(REPLACE "#define " "" _qore_stack_usage_macros "${_qore_stack_usage_macros}")
    string(REPLACE " " "=" _qore_stack_usage_macros "${_qore_stack_usage_macros}")
    string(REPLACE ";" " " _qore_stack_usage_macros "${_qore_stack_usage_macros}")
    # the budgets are calibrated for the single compilation unit, as it is compiled: split into the interpreter's call
    # path and the rest (SINGLE_COMPILATION_UNIT_SPLIT, as CI's build.sh compiles it) or not (qore#8725); a chunked or
    # separate-units build inlines differently
    include(QoreStackUsageConfig)
    qore_stack_usage_unit_entries(_qore_stack_usage_units)
    file(WRITE "${CMAKE_BINARY_DIR}/stack-usage-config.txt"
        "# written by CMake for tools/check-stack-usage.py\n"
        "compiler=${CMAKE_CXX_COMPILER_ID}\n"
        "compiler-version=${CMAKE_CXX_COMPILER_VERSION}\n"
        "build-type=${QORE_LIB_BUILD_TYPE_VALUE}\n"
        "build-type-flags=${_qore_lib_build_type_flags}\n"
        "cxx-flags=${CMAKE_CXX_FLAGS}\n"
        "hardening=${_qore_stack_usage_macros}\n"
        "ipo=${QORE_LIB_IPO_VALUE}\n"
        "${_qore_stack_usage_units}"
        "target=${QORE_LIB_TARGET_VALUE}\n")
endif()

# prepare qore target
add_executable(qore ${QORE_CPP_SRC})
include("${CMAKE_SOURCE_DIR}/cmake/QoreGlibcJemalloc.cmake")
qore_link_glibc_jemalloc(qore)
add_dependencies(qore qore-aot-link-config)
target_link_libraries(qore libqore)
# the objects of the executable are compiled position-independent as for a shared library (-fPIC, not -fPIE), so
# that they reach libqore's data (ex: QCS_DEFAULT) through the GOT instead of copy relocations, which put copies of
# the data in the executable: a binary module loaded with its dependencies isolated binds to libqore's own data,
# which a copy would leave unwritten, and Qore does not isolate modules in an executable with such copies (qore#8402)
if (UNIX AND NOT APPLE AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    target_compile_options(qore PRIVATE -fPIC)
endif()
add_executable(qore-substring-view-test EXCLUDE_FROM_ALL
    examples/test/qore/strings/substring_view_index.cpp)
target_include_directories(qore-substring-view-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-substring-view-test PRIVATE libqore)
add_executable(qore-substring-view-mutation-test examples/test/qore/strings/substring_view_mutation.cpp)
target_include_directories(qore-substring-view-mutation-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-substring-view-mutation-test PRIVATE libqore)
add_executable(qore-char-offsets-test examples/test/qore/strings/char-offsets/char_offsets.cpp)
target_include_directories(qore-char-offsets-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-char-offsets-test PRIVATE libqore)
add_executable(qore-byte-offsets-test examples/test/qore/strings/byte-offsets/byte_offsets.cpp)
target_include_directories(qore-byte-offsets-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-byte-offsets-test PRIVATE libqore)
add_executable(qore-ascii-string-index-test examples/test/qore/strings/ascii_string_index.cpp)
target_include_directories(qore-ascii-string-index-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-ascii-string-index-test PRIVATE libqore)
add_executable(qore-ir-pointer-slot-test examples/test/ir/ir-pointer-slot/ir_pointer_slot.cpp)
target_include_directories(qore-ir-pointer-slot-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-ir-pointer-slot-test PRIVATE libqore)
add_executable(qore-number-round-trip-test EXCLUDE_FROM_ALL
    examples/test/qore/vars/number_round_trip.cpp)
target_include_directories(qore-number-round-trip-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-number-round-trip-test PRIVATE libqore)
add_executable(qore-date-add-test examples/test/qore/vars/date_add.cpp)
target_include_directories(qore-date-add-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-date-add-test PRIVATE libqore)
add_executable(qore-relative-seconds-test examples/test/qore/functions/relative_seconds.cpp)
target_include_directories(qore-relative-seconds-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-relative-seconds-test PRIVATE libqore)
add_executable(qore-hash-lookup-test examples/test/qore/misc/hash_lookup.cpp)
target_include_directories(qore-hash-lookup-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-hash-lookup-test PRIVATE libqore)
add_executable(qore-keyed-hash-test examples/test/qore/misc/keyed_hash.cpp)
target_include_directories(qore-keyed-hash-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-keyed-hash-test PRIVATE libqore)
add_executable(qore-aot-dot-target-test examples/test/ir/aot_dot_target.cpp)
target_include_directories(qore-aot-dot-target-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-dot-target-test PRIVATE libqore)
# the in-place int push helpers of native code (#5578); see examples/test/ir/IRNativeIntListPush.qtest
add_executable(qore-native-int-list-push-test examples/test/ir/native_int_list_push.cpp)
target_include_directories(qore-native-int-list-push-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-native-int-list-push-test PRIVATE libqore)
add_executable(qore-user-signature-link-test examples/test/ir/user_signature_link.cpp)
target_include_directories(qore-user-signature-link-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-user-signature-link-test PRIVATE libqore)
add_executable(qore-dl-error-test examples/test/qore/misc/dl-error/dl_error_one_line.cpp)
target_include_directories(qore-dl-error-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
# qore#8039: a binary module that the dynamic loader cannot load, as the library that it needs is in a directory that
# the loader does not search (no run path, not next to the module, not in the library path of the tests); see
# examples/test/qore/misc/dl-error/dl-error-one-line.qtest.  Neither is installed
add_library(qore-dl-error-dep SHARED examples/test/qore/misc/dl-error/dl_error_dep.cpp)
set_target_properties(qore-dl-error-dep PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dl-error-test-dep
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dl-error-test-dep)
add_library(qore-dl-error-probe MODULE examples/test/qore/misc/dl-error/dl_error_probe_module.cpp)
target_link_libraries(qore-dl-error-probe PRIVATE qore-dl-error-dep)
set_target_properties(qore-dl-error-probe PROPERTIES
    PREFIX "" OUTPUT_NAME QoreDlErrorProbe SUFFIX ".qmod"
    SKIP_BUILD_RPATH TRUE
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dl-error-test)
add_executable(qore-aot-ir-instruction-test examples/test/ir/aot_ir_instruction_validation.cpp)
target_include_directories(qore-aot-ir-instruction-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-ir-instruction-test PRIVATE libqore)
add_executable(qore-aot-metadata-checksum-test examples/test/ir/aot_metadata_checksum.cpp lib/xxhash.cpp)
target_include_directories(qore-aot-metadata-checksum-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-metadata-checksum-test PRIVATE libqore)
add_executable(qore-aot-ir-value-ids-test examples/test/ir/aot_ir_value_ids.cpp)
target_include_directories(qore-aot-ir-value-ids-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-ir-value-ids-test PRIVATE libqore)
add_executable(qore-ir-local-probe-set-test examples/test/ir/ir_local_probe_set.cpp)
target_include_directories(qore-ir-local-probe-set-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-ir-local-probe-set-test PRIVATE libqore)
add_executable(qore-aot-ir-statement-locations-test examples/test/ir/aot_ir_statement_locations.cpp)
target_include_directories(qore-aot-ir-statement-locations-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-ir-statement-locations-test PRIVATE libqore)
add_executable(qore-aot-lvalue-path-ref-rv-test examples/test/ir/aot_lvalue_path_ref_rv.cpp)
target_include_directories(qore-aot-lvalue-path-ref-rv-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-lvalue-path-ref-rv-test PRIVATE libqore)
# the second word of required features of the AOT header (qore#8615)
add_executable(qore-aot-feature-words-test examples/test/ir/aot_feature_words.cpp)
target_include_directories(qore-aot-feature-words-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-feature-words-test PRIVATE libqore)
add_executable(qore-aot-ir-verify-test examples/test/ir/aot_ir_verify.cpp)
target_include_directories(qore-aot-ir-verify-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-ir-verify-test PRIVATE libqore)
# the late exception-edge elision of an invoke keeps the handler's phis while the block still branches there (qore#7904)
add_executable(qore-late-exception-edge-phi-test examples/test/ir/late_exception_edge_phi.cpp)
target_include_directories(qore-late-exception-edge-phi-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-late-exception-edge-phi-test PRIVATE libqore)
add_executable(qore-aot-builtin-type-path-test examples/test/ir/aot_builtin_type_path_cache.cpp)
target_include_directories(qore-aot-builtin-type-path-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-builtin-type-path-test PRIVATE libqore)
add_executable(qore-aot-concrete-hashdecl-test examples/test/ir/aot_concrete_hashdecl_cache.cpp)
target_include_directories(qore-aot-concrete-hashdecl-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-concrete-hashdecl-test PRIVATE libqore)
add_executable(qore-declaration-owner-test examples/test/qore/misc/declaration_owner.cpp)
target_include_directories(qore-declaration-owner-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-declaration-owner-test PRIVATE libqore)
# each parse with only_first_except reports its first error
add_executable(qore-parse-first-exception-test examples/test/qore/classes/Program/parse_first_exception_only.cpp)
target_include_directories(qore-parse-first-exception-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-parse-first-exception-test PRIVATE libqore)
# A Program released with QoreProgram::deref() without being cleared stays allocated while its namespaces refer to it
# (qore#8902); the test uses POSIX APIs (dlsym() with RTLD_DEFAULT from <dlfcn.h>)
if (UNIX)
    add_executable(qore-program-deref-no-sink-test
        examples/test/qore/classes/Program/program-deref-no-sink/program_deref_no_sink.cpp)
    target_include_directories(qore-program-deref-no-sink-test PRIVATE
        ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
    target_link_libraries(qore-program-deref-no-sink-test PRIVATE libqore ${CMAKE_DL_LIBS})
endif()
# Exercise the production AOT IR decoder with crafted serialized instructions.
add_executable(qore-aot-ir-opcode-test examples/test/ir/aot_ir_opcode_validation.cpp)
target_include_directories(qore-aot-ir-opcode-test PRIVATE
    ${CMAKE_BINARY_DIR} ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-aot-ir-opcode-test PRIVATE libqore)
# the module cleanup test uses POSIX APIs (mkdtemp(), alarm())
if (UNIX)
    add_executable(qore-module-cleanup-unlocked-test examples/test/qore/misc/module_cleanup_unlocked.cpp)
    target_include_directories(qore-module-cleanup-unlocked-test PRIVATE
        ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
    target_link_libraries(qore-module-cleanup-unlocked-test PRIVATE libqore)
endif()
add_executable(qore-hash-key-cancel-test examples/test/qore/misc/hash_key_cancel.cpp)
target_include_directories(qore-hash-key-cancel-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-hash-key-cancel-test PRIVATE libqore)
add_executable(qore-number-decimal-string-cancel-test examples/test/cpp/number_decimal_string_cancel_test.cpp)
target_include_directories(qore-number-decimal-string-cancel-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-number-decimal-string-cancel-test PRIVATE libqore)
add_executable(qore-stream-peek-test examples/test/qore/streams/stream_peek.cpp)
target_include_directories(qore-stream-peek-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR} ${ICONV_INCLUDE_DIR})
# the readers keep an IconvHelper for text in stateful encodings, which is inline
target_link_libraries(qore-stream-peek-test PRIVATE libqore ${ICONV_LIBRARY})
add_executable(qore-stream-writer-ints-test examples/test/qore/streams/stream_writer_ints.cpp)
target_include_directories(qore-stream-writer-ints-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR} ${ICONV_INCLUDE_DIR})
# the readers keep an IconvHelper for text in stateful encodings, which is inline
target_link_libraries(qore-stream-writer-ints-test PRIVATE libqore ${ICONV_LIBRARY})
add_executable(qore-string-offset-bounds-test examples/test/qore/strings/string_offset_bounds.cpp)
target_include_directories(qore-string-offset-bounds-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-string-offset-bounds-test PRIVATE libqore)
add_executable(qore-utf8-validation-test examples/test/qore/strings/utf8_validation.cpp)
target_include_directories(qore-utf8-validation-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR} ${ICONV_INCLUDE_DIR})
# the test calls iconv through IconvHelper, which is inline
target_link_libraries(qore-utf8-validation-test PRIVATE libqore ${ICONV_LIBRARY})
add_executable(qore-utf16-validation-test examples/test/qore/strings/utf16_validation.cpp)
target_include_directories(qore-utf16-validation-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR} ${ICONV_INCLUDE_DIR})
# the test calls the validation of IconvHelper, which is inline
target_link_libraries(qore-utf16-validation-test PRIVATE libqore ${ICONV_LIBRARY})
# the character functions of the multi-byte encodings against the platform's iconv (qore#6796)
add_executable(qore-multibyte-iconv-parity-test examples/test/qore/strings/multibyte_iconv_parity.cpp)
target_include_directories(qore-multibyte-iconv-parity-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${ICONV_INCLUDE_DIR})
target_link_libraries(qore-multibyte-iconv-parity-test PRIVATE libqore ${ICONV_LIBRARY})
# the keep-alive interval policy of QUIC connections is header-only, so the test needs no library
add_executable(qore-quic-keep-alive-test examples/test/qore/misc/quic_keep_alive.cpp)
target_include_directories(qore-quic-keep-alive-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
# the poll timeout policy of QUIC operations is header-only, so the test needs no library
add_executable(qore-quic-poll-timeout-test examples/test/qore/misc/quic_poll_timeout.cpp)
target_include_directories(qore-quic-poll-timeout-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
# the lock-free publication of the state of the HTTP fast routes (HttpFastPublished) uses only the C++ standard
# library, so the test needs no libqore
add_executable(qore-http-fast-published-test examples/test/qore/misc/http_fast_published.cpp)
target_include_directories(qore-http-fast-published-test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-http-fast-published-test PRIVATE Threads::Threads)
add_executable(qore-asn1-time-test EXCLUDE_FROM_ALL
    examples/test/qore/classes/SSLCertificate/asn1_time.cpp)
target_include_directories(qore-asn1-time-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR})
target_link_libraries(qore-asn1-time-test PRIVATE libqore ${OPENSSL_LIBRARIES})
# the thread cleanup list changed while foreign threads end (qore#8090)
add_executable(qore-thread-cleanup-list-test examples/test/qore/threads/thread_cleanup_list.cpp)
target_include_directories(qore-thread-cleanup-list-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-thread-cleanup-list-test PRIVATE libqore Threads::Threads)
add_executable(qore-native-thread-cleanup-test
    examples/test/qore/classes/ThreadPool/native_thread_cleanup.cpp)
target_include_directories(qore-native-thread-cleanup-test PRIVATE
    ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-native-thread-cleanup-test PRIVATE libqore Threads::Threads)
if (UNIX)
    add_executable(qore-stdio-startup-test
        examples/test/qore/misc/stdio/stdio-native.cpp)
    target_include_directories(qore-stdio-startup-test PRIVATE
        ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
    target_link_libraries(qore-stdio-startup-test PRIVATE libqore)
    add_executable(qore-fork-before-init-test
        examples/test/qore/misc/fork-before-init/fork-before-init.cpp)
    target_include_directories(qore-fork-before-init-test PRIVATE
        ${CMAKE_BINARY_DIR}/include ${CMAKE_SOURCE_DIR}/include)
    target_link_libraries(qore-fork-before-init-test PRIVATE libqore)
endif()
#add_executable(qr ${QR_CPP_SRC})
#target_link_libraries(qr libqore)

if (SINGLE_COMPILATION_UNIT)
    set(QORE_IR_PHASE0_SMOKE_RUNTIME_SRC ${LIBQORE_SCU_SRC} ${LIBQORE_EXTRA_SRC})
else (SINGLE_COMPILATION_UNIT)
    set(QORE_IR_PHASE0_SMOKE_RUNTIME_SRC ${LIBQORE_QPP_CPP_SRC} ${LIBQORE_CPP_SRC} ${LIBQORE_ASM_SRC})
endif (SINGLE_COMPILATION_UNIT)

add_executable(qore-ir-phase0-smoke EXCLUDE_FROM_ALL
    examples/test/ir/phase0_metadata_smoke.cpp
    ${QORE_IR_PHASE0_SMOKE_RUNTIME_SRC})
add_dependencies(qore-ir-phase0-smoke QPP_GENERATED_FILES BISON_GENERATED_FILES FLEX_GENERATED_FILES UpdateGitRevision qore-aot-runtime-identity)
qore_compile_race_guard(qore-ir-phase0-smoke)
target_compile_definitions(qore-ir-phase0-smoke PRIVATE
    _QORE_LIB_INTERN
    HAVE_UNIX_CONFIG_H
    MODULE_DIR="${MODULE_DIR}"
    MODULE_VER_DIR="${MODULE_VER_DIR}"
    USER_MODULE_DIR="${USER_MODULE_DIR}"
    USER_MODULE_VER_DIR="${USER_MODULE_VER_DIR}"
    QORE_INSTALL_PREFIX="${CMAKE_INSTALL_PREFIX}")
if (APPLE)
    target_compile_definitions(qore-ir-phase0-smoke PRIVATE __APPLE_USE_RFC_3542)
endif()
target_include_directories(qore-ir-phase0-smoke PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${BZIP2_INCLUDE_DIR}
    ${ICONV_INCLUDE_DIR}
    ${MPFR_INCLUDE_DIRS}
    ${GMP_INCLUDE_DIRS}
    ${LIBQORE_OPTIONAL_INCLUDE_DIRS}
    ${OPENSSL_INCLUDE_DIR}
    ${PCRE2_INCLUDE_DIRS}
    ${ZLIB_INCLUDE_DIRS}
    ${LLVM_INCLUDE_DIRS})
target_link_libraries(qore-ir-phase0-smoke PRIVATE ${QORE_LIBS})
if (APPLE)
    # These executables compile the runtime themselves, including the module signature check.
    target_link_libraries(qore-ir-phase0-smoke PRIVATE ${SECURITY_FRAMEWORK} ${CORE_FOUNDATION_FRAMEWORK})
endif()
if(LLVM_LIBS)
    target_link_libraries(qore-ir-phase0-smoke PRIVATE ${LLVM_LIBS})
elseif(TARGET LLVM::LLVM)
    target_link_libraries(qore-ir-phase0-smoke PRIVATE LLVM::LLVM)
endif()
if (WIN32 OR MINGW OR MSYS)
    target_compile_definitions(qore-ir-phase0-smoke PRIVATE BUILDING_DLL)
    target_link_libraries(qore-ir-phase0-smoke PRIVATE ${WINSOCKET_LIBRARIES})
endif (WIN32 OR MINGW OR MSYS)
if (ADDRESS_SANITIZER)
    target_compile_options(qore-ir-phase0-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
    target_link_options(qore-ir-phase0-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
endif()

# JSON C++ API smoke test.  Unlike the IR smoke targets above this deliberately links
# only libqore and includes only installed public headers -- it resolves the json module's
# QoreJsonApi struct through q_get_module_cpp_api() exactly as a builtin binary module
# (ex: avro) consumes it, with no Qore-language code involved.  Run it against the build
# tree with:
#   QORE_MODULE_DIR=build/modules/json LD_LIBRARY_PATH=build build/qore-json-cpp-api-smoke
add_executable(qore-json-cpp-api-smoke EXCLUDE_FROM_ALL
    examples/test/json/json_cpp_api.cpp)
add_dependencies(qore-json-cpp-api-smoke libqore json)
target_include_directories(qore-json-cpp-api-smoke PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(qore-json-cpp-api-smoke PRIVATE libqore)

# Vendored bigint copy regression; independent of libqore and safe to run under Valgrind.
add_executable(qore-json-bigint-test EXCLUDE_FROM_ALL examples/test/json/jsoncons_bigint.cpp)
target_include_directories(qore-json-bigint-test PRIVATE
    ${CMAKE_SOURCE_DIR}/modules/json/third-party/jsoncons/include)
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(qore-json-bigint-test PRIVATE -Werror=maybe-uninitialized)
endif()

# Stable XXH32/XXH64 results are required by AOT artifacts and cache identities.
add_executable(qore-xxhash-compat-test EXCLUDE_FROM_ALL
    examples/test/hash/xxhash_compat.cpp lib/xxhash.cpp)
target_include_directories(qore-xxhash-compat-test PRIVATE ${CMAKE_SOURCE_DIR}/include)

# Sets the checksum of the AOT metadata of a module again after a test patched it (qore#6451).
add_executable(qore-aot-reseal examples/test/ir/aot_reseal.cpp lib/xxhash.cpp)
target_include_directories(qore-aot-reseal PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_executable(qore-ir-plugin-registry-smoke EXCLUDE_FROM_ALL
    examples/test/ir/plugin_registry_smoke.cpp
    ${QORE_IR_PHASE0_SMOKE_RUNTIME_SRC})
add_dependencies(qore-ir-plugin-registry-smoke QPP_GENERATED_FILES BISON_GENERATED_FILES FLEX_GENERATED_FILES UpdateGitRevision qore-aot-runtime-identity)
target_compile_definitions(qore-ir-plugin-registry-smoke PRIVATE
    _QORE_LIB_INTERN
    HAVE_UNIX_CONFIG_H
    MODULE_DIR="${MODULE_DIR}"
    MODULE_VER_DIR="${MODULE_VER_DIR}"
    USER_MODULE_DIR="${USER_MODULE_DIR}"
    USER_MODULE_VER_DIR="${USER_MODULE_VER_DIR}"
    QORE_INSTALL_PREFIX="${CMAKE_INSTALL_PREFIX}")
if (APPLE)
    target_compile_definitions(qore-ir-plugin-registry-smoke PRIVATE __APPLE_USE_RFC_3542)
endif()
target_include_directories(qore-ir-plugin-registry-smoke PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${BZIP2_INCLUDE_DIR}
    ${ICONV_INCLUDE_DIR}
    ${MPFR_INCLUDE_DIRS}
    ${GMP_INCLUDE_DIRS}
    ${LIBQORE_OPTIONAL_INCLUDE_DIRS}
    ${OPENSSL_INCLUDE_DIR}
    ${PCRE2_INCLUDE_DIRS}
    ${ZLIB_INCLUDE_DIRS}
    ${LLVM_INCLUDE_DIRS})
target_link_libraries(qore-ir-plugin-registry-smoke PRIVATE ${QORE_LIBS})
if (APPLE)
    # These executables compile the runtime themselves, including the module signature check.
    target_link_libraries(qore-ir-plugin-registry-smoke PRIVATE ${SECURITY_FRAMEWORK} ${CORE_FOUNDATION_FRAMEWORK})
endif()
if(LLVM_LIBS)
    target_link_libraries(qore-ir-plugin-registry-smoke PRIVATE ${LLVM_LIBS})
elseif(TARGET LLVM::LLVM)
    target_link_libraries(qore-ir-plugin-registry-smoke PRIVATE LLVM::LLVM)
endif()
if (WIN32 OR MINGW OR MSYS)
    target_compile_definitions(qore-ir-plugin-registry-smoke PRIVATE BUILDING_DLL)
    target_link_libraries(qore-ir-plugin-registry-smoke PRIVATE ${WINSOCKET_LIBRARIES})
endif (WIN32 OR MINGW OR MSYS)
if (ADDRESS_SANITIZER)
    target_compile_options(qore-ir-plugin-registry-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
    target_link_options(qore-ir-plugin-registry-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
endif()

add_executable(qore-arrow-c-data-smoke EXCLUDE_FROM_ALL
    examples/test/ir/arrow_c_data_smoke.cpp)
target_link_libraries(qore-arrow-c-data-smoke PRIVATE libqore)
target_include_directories(qore-arrow-c-data-smoke PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_SOURCE_DIR}/include)
if (WIN32 OR MINGW OR MSYS)
    target_compile_definitions(qore-arrow-c-data-smoke PRIVATE BUILDING_DLL)
    target_link_libraries(qore-arrow-c-data-smoke PRIVATE ${WINSOCKET_LIBRARIES})
endif (WIN32 OR MINGW OR MSYS)
if (ADDRESS_SANITIZER)
    target_compile_options(qore-arrow-c-data-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
    target_link_options(qore-arrow-c-data-smoke PRIVATE -fno-omit-frame-pointer -fsanitize=address)
endif()

add_subdirectory(examples/plugins/sample-buffer EXCLUDE_FROM_ALL)

# qcc - Qore Code Compiler (AOT)
add_executable(qcc qcc-main.cpp)
if (QORE_UNUSED_WARNINGS_ENABLED)
    target_compile_options(qcc PRIVATE ${_qore_unused_flags})
endif()
# qcc's test hooks run a command named in the environment at fixed points of a compile (QORE_QCC_TEST_*_COMMAND, see
# qcc_run_test_hook() in qcc-main.cpp), for the tests that change a source while qcc compiles, and after every file
# that qcc opens (QORE_QCC_TEST_FILE_OPEN_COMMAND, qcc_test_file_opened(); QORE_QCC_TEST_FDOPEN_FAIL fails the stream
# of a file, qcc_test_fdopen_fails()), for the test of the close-on-exec flag of its files; a qcc that is
# packaged must never run a command taken from its environment, so they are only in a debug build by default, and
# CI's release builds enable them explicitly.  Like any option(), the value is cached at the first configure of a build
# directory: changing CMAKE_BUILD_TYPE later does not change it; pass -DQORE_QCC_TEST_HOOKS=ON|OFF to change it
if (QORE_BUILD_TYPE_LWR STREQUAL "debug")
    set(_QORE_QCC_TEST_HOOKS_DEFAULT ON)
else()
    set(_QORE_QCC_TEST_HOOKS_DEFAULT OFF)
endif()
option(QORE_QCC_TEST_HOOKS "build qcc with its test hooks, which run commands from the environment (tests only)"
    ${_QORE_QCC_TEST_HOOKS_DEFAULT})
if (QORE_QCC_TEST_HOOKS)
    target_compile_definitions(qcc PRIVATE QORE_QCC_TEST_HOOKS=1)
endif()
add_dependencies(qcc qore-aot-link-config)
# position-independent as the objects of the qore executable (see above), so that qcc, which loads binary modules
# too, has no copy relocations of the data of the libraries, and modules are isolated in it (qore#8402)
if (UNIX AND NOT APPLE AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    target_compile_options(qcc PRIVATE -fPIC)
endif()
target_include_directories(qcc PRIVATE ${ZSTD_INCLUDE_DIRS} ${ZSTD_INCLUDE_DIR})
qore_link_glibc_jemalloc(qcc)
target_link_libraries(qcc libqore ${ZLIB_LIBRARIES} ${QORE_ZSTD_LIBS} ${CMAKE_DL_LIBS})
target_compile_definitions(qcc PRIVATE
    QORE_QCC_INSTALL_INCLUDE_DIR="${CMAKE_INSTALL_FULL_INCLUDEDIR}"
    QORE_QCC_INSTALL_LIBDIR="${CMAKE_INSTALL_FULL_LIBDIR}")
# Development header discovery belongs beside the build-tree library, not in the
# installed compiler. Keep the path relative so moving a checkout still works.
file(RELATIVE_PATH _QORE_QCC_SOURCE_INCLUDE "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/include")
file(WRITE "${CMAKE_BINARY_DIR}/qcc-build-paths.conf" "qcc-build-paths-v1\n${_QORE_QCC_SOURCE_INCLUDE}\n")
# see _QORE_AOT_SANITIZE_FLAGS
target_compile_definitions(qcc PRIVATE QORE_QCC_SANITIZE_FLAGS="${_QORE_AOT_SANITIZE_FLAGS}")

# qcc format-version fingerprint.  Purpose: decouple qmod rebuilds from
# libqore.so / qcc binary mtime.  Without this, any libqore source
# change relinks libqore → relinks qcc → all 238 qmods rebuild even
# when the change has nothing to do with the AOT binary format
# (e.g. unrelated runtime-only fixes).
#
# The fingerprint tracks only files and build settings that actually affect
# qmod output:
# the wire-format headers, the writer, the compile pipeline, the IR
# opcode/lowering headers, signature/local metadata construction, and
# qcc itself.  QoreAOTRuntime.cpp is included because it owns slot-map
# metadata deserialization and registration; stale qmods can otherwise
# survive a runtime rebuild and fail with unsupported AOT slot metadata.
#
# If a file affecting qmod output is missed here, it would cause
# silently stale qmods.  The feature-flag machinery
# (QORE_AOT_SUPPORTED_FEATURES) catches wire-format drift at load
# time, but behavioral drift (e.g. slot-map layout changes) wouldn't
# be caught — err on the side of including rather than excluding.
# Keep the handler .cpp files explicit: they are #include'd by registry
# .cpp files, but this custom command does not inherit compiler depfile
# scanning from the libqore/qcc compilation rules.
set(_qcc_format_sources
    # the values of the functional domains and parse restrictions (QDOM_*, PO_*, and the extended options above bit 63
    # with the positive and free option masks in QoreParseOptions.cpp) and how the domains map to the restrictions: an
    # AOT module records the domains that its code uses, the domains its header declares, the parse options of its
    # header and of its module commands and the restrictions of its dependencies as these bits, which the loader
    # compares with the restrictions of the Program loading it (qore#7526)
    ${CMAKE_SOURCE_DIR}/include/qore/Restrictions.h
    ${CMAKE_SOURCE_DIR}/lib/QoreParseOptions.cpp
    # Lexical compatibility semantics change AST/native runtime boundaries without changing the AOT layout.
    ${CMAKE_SOURCE_DIR}/include/qore/intern/LexicalSemanticPolicy.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ParseNode.h
    # Lexical native eligibility changes which source bodies/initializers qcc can compile.
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreNativeParseInfo.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ParserSupport.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/StatementBlock.h
    ${CMAKE_SOURCE_DIR}/lib/parser.ypp
    ${CMAKE_SOURCE_DIR}/lib/scanner.lpp
    ${CMAKE_SOURCE_DIR}/lib/StatementBlock.cpp
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOT.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTBinary.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTExprNodeRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTExprRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTExprSlotRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTInstRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIR.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRAnalysis.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRIntrinsic.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRBuilder.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRExprRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRLowering.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRToLLVM.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRFrameCheck.h
    # the NaN-boxing constants that the code generators emit
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreValueEncoding.h
    # generated code tests qore_es_private::pending at its offset (QoreIRToLLVM::emitPendingExceptionTest(), #6370)
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreException.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRVerifier.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreOpcodeRegistry.h
    # the layout of the data that generated code reads by index (QoreNativeEntrySlots) and the runtime helpers it calls
    ${CMAKE_SOURCE_DIR}/include/qore/intern/JITRuntime.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreCastOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/Function.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/LocalVar.h
    ${CMAKE_SOURCE_DIR}/lib/Function.cpp
    # the parse-time type matching and overload scoring (QoreTypeInfo::parseAccepts(), the QoreTypeSpec match handlers
    # and registry, QoreFunction::parseFindVariant() in Function.cpp) decide which variant of an overloaded function
    # or method a call binds to and which conversion it needs, and qcc bakes that choice into the object; a change to
    # them left stale qmods in use (qore#9142).  QoreTypeSpecMatchHandlers.cpp is #include'd by the registry and is
    # listed explicitly (see above).  cmake/QoreParseDecisionSources.cmake lists the files that decide parse-time
    # choices and the configure fails when one is missing here
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreTypeInfo.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreTypeSpec.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreTypeSpecMatchRegistry.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreParseTypeInfo.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreArithmeticParseType.h
    ${CMAKE_SOURCE_DIR}/lib/QoreTypeInfo.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreTypeSpecMatchHandlers.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreTypeSpecMatchRegistry.cpp
    # the declarations that the match handlers compare: the compatibility of classes (qore_class_private::equal() and
    # parseEqual() in QoreClassIntern.h, parseCheckCompatibleClass() in QoreClass.cpp, above), of hashdecls
    # (typed_hash_decl_private::equal() and parseEqual(), HashDeclMemberInfo::equal()) and of enums
    # (qore_enum_decl_private::equal() and parseEqual())
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreClassIntern.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/typed_hash_decl_private.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/qore_enum_decl_private.h
    ${CMAKE_SOURCE_DIR}/lib/TypedHashDecl.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreEnumDecl.cpp
    # the class signature hashes (qore_class_private::initializeIntern(), do_sig(), do_variant_sig(),
    # SignatureHash) and class paths (QoreClass::getNamespacePath()) that CLASSES records and type paths store; a
    # change in how they are computed would leave a module's classes incompatible with, or wrongly compatible with,
    # those that the runtime computes (qore#7397)
    ${CMAKE_SOURCE_DIR}/lib/QoreClass.cpp
    # the location of a namespace that a binary module creates (qore_ns_private::getPathString(), inline in
    # QoreNamespaceIntern.h) and the path that a builtin class is signed with (QoreNamespace::addSystemClass()) decide
    # the class paths and identities that images record (qore#8665)
    ${CMAKE_SOURCE_DIR}/lib/QoreNamespace.cpp
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreNamespaceIntern.h
    ${CMAKE_SOURCE_DIR}/lib/QoreAOT.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTBinary.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprHandlers.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprNodeHandlers.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprNodeRegistry.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprRegistry.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprSlotHandlers.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTExprSlotRegistry.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTInstRegistry.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTRuntime.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreCastOperatorNode.cpp
    # Argument hint boundaries affect inferred types embedded in compiled modules.
    ${CMAKE_SOURCE_DIR}/lib/QoreParseListNode.cpp
    # The declared type of a fold and of $1 in its expression decides which calls and conversions are compiled.
    ${CMAKE_SOURCE_DIR}/lib/QoreFoldlOperatorNode.cpp
    # The declared type of a select decides the same.
    ${CMAKE_SOURCE_DIR}/lib/QoreSelectOperatorNode.cpp
    # The declared type of a slice decides the same.
    ${CMAKE_SOURCE_DIR}/lib/QoreSquareBracketsRangeOperatorNode.cpp
    # The element type or value type of the result of a map, which compiled code creates its list or hash with.
    ${CMAKE_SOURCE_DIR}/lib/QoreMapOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreMapSelectOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreHashMapOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreHashMapSelectOperatorNode.cpp
    # Operators whose parse initialization stores a form for the types of the operands (int, float or bool), or takes
    # the int form of the node in place of the general one: compiled code makes the operation of that form.  An operator
    # that gets such a form belongs here.
    ${CMAKE_SOURCE_DIR}/lib/QoreDivisionOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalLessThanOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalLessThanOrEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalGreaterThanOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalGreaterThanOrEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePlusEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreMinusEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePreIncrementOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePreDecrementOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePostIncrementOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePostDecrementOperatorNode.cpp
    # The headers name the stored form for the lowering.
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreDivisionOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalLessThanOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalLessThanOrEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalGreaterThanOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalGreaterThanOrEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/lib/QoreIRBuilder.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRAnalysis.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRIntrinsic.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRExprHandlers.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRExprRegistry.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRLowering.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRToLLVM.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRToLLVMOwnedEntries.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRFrameCheck.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRVerifier.cpp
    # the analysis of the parameters that take their arguments over, compiled from QoreIRVerifier.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRTakeOver.cpp
    ${CMAKE_SOURCE_DIR}/qcc-main.cpp
    # The type and the value of a constant, which replace its name.
    ${CMAKE_SOURCE_DIR}/lib/ConstantList.cpp
    # The type of a variable by its kind, and the declared type of a global variable.
    ${CMAKE_SOURCE_DIR}/include/qore/intern/VarRefNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/Variable.h
    # The parse initialization of the other expressions and statements, the code that keeps the types that it finds for
    # variables, and the headers of nodes that name a fixed type: they decide the type of an expression, the node that
    # replaces it and whether its type is inferred or comes from the target of a reference, and compiled code follows
    # each of these.  The configure finds these files by their content (cmake/QoreParseDecisionSources.cmake) and fails
    # when one is missing here.
    ${CMAKE_SOURCE_DIR}/include/qore/intern/BackgroundLValueRootNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/BackquoteNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/BreakStatement.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/CaseNodeWithOperator.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ConstantList.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ContextRowNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ContinueStatement.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/FunctionCallNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/NewComplexTypeNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ObjectMethodReferenceNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAmbientDateLiteral.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAssignmentOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreBackgroundOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreBinaryLValueOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreBinaryNotOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreClosureParseNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreDeleteOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreDotEvalOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreElementsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreExistsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreImplicitElementNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreInstanceOfOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIntPostIncrementOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIterateOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreKeysOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalAbsoluteEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalAbsoluteNotEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalAndOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalComparisonOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreLogicalNotOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreMapOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreMultiplyEqualsOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreParseAnalysis.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QorePostIncrementOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QorePreIncrementOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreProgramObjectLockOps.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreRegexExtractOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreRegexMatchOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreRegexNMatchOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreSelectOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreSquareBracketsRangeOperatorNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ScopedObjectCallNode.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/ThreadExitStatement.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/qore_thread_intern.h
    ${CMAKE_SOURCE_DIR}/lib/AbstractQoreNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/AbstractStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/AssertStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/BarewordNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/BinaryNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/CallReferenceNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ClassRefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ComplexContextrefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ContextRowNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ContextStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ContextrefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/DateTimeNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/DebugStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/DoWhileStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ExpressionStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/FindNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ForEachStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ForStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/FunctionCallNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/IfStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/NewComplexTypeNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/OnBlockExitStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAndEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreAssignmentOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreBackgroundOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreBinaryAndOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreBinaryNotOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreBinaryOrOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreBinaryXorOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreChompOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreClosureParseNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreDeleteOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreDivideEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreDotEvalOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreElementsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreEllipsesNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreExistsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreExtractOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreHashNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreHashObjectDereferenceOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreImplicitArgumentNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreInstanceOfOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIterateOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreKeysOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLib.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreListAssignmentOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreListNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalAbsoluteEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalAndOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalComparisonOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreLogicalNotOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreMinusOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreModuloEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreModuloOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreMultiplicationOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreMultiplyEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreNothingNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreNullCoalescingOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreNullNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreNumberNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreObject.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreOrEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreParseContext.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreParseHashNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QorePlusOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreQuestionMarkOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreRangeOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreReadReferenceOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreRegexExtractOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreRegexMatchOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreRegexSubstOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreRemoveOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreShiftLeftEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreShiftLeftOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreShiftOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreShiftRightEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreShiftRightOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreSpliceOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreSquareBracketsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreStreamingOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreStringNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreTransliterationOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreTrimOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreUnaryMinusOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreUnaryPlusOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreUnshiftOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreValueCoalescingOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreXorEqualsOperatorNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/ReferenceNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/RethrowStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ReturnStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ScopedRefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/SelfVarrefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/StaticClassVarRefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/SummarizeStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/SwitchStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/ThrowStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/TryStatement.cpp
    ${CMAKE_SOURCE_DIR}/lib/VarRefNode.cpp
    ${CMAKE_SOURCE_DIR}/lib/Variable.cpp
    ${CMAKE_SOURCE_DIR}/lib/WhileStatement.cpp
)

# AOT/IR sources deliberately kept OUT of the fingerprint above.
#
# The fingerprint answers one question: would qcc, run again, produce a
# different object?  A file that cannot change the answer must stay out, or
# every edit to it rebuilds the whole .qo cache of every consumer for nothing.
# A file that CAN change the answer must go in, or a consumer keeps objects
# built by a compiler that no longer exists -- a failure that surfaces as a
# link or deferred-resolution error naming a file nobody touched.
#
#   QoreIRInterpreter  executes IR in the interpreted/JIT tiers; it emits no
#                      object content.  It is only out because the one helper
#                      the AOT compiler shared with it, extractLValueBaseVarRef(),
#                      now lives in QoreIRAnalysis.cpp -- if the compiler ever
#                      calls into the interpreter again, this decision changes.
#                      QoreIRInterpreterGivenArgs.cpp compiles part of it (its
#                      calls that give their temporary arguments) in a unit of
#                      its own, and is out for the same reason.
#   QoreIRPrinter      diagnostic IR dumps to stderr behind a debug flag.
#   QoreIRPointerSlot  how the IR interpreter keeps the addresses of the objects
#                      that a frame owns in its value slots, at run time; native
#                      code keeps these handles in SSA values, and the runtime
#                      functions that allocate them only check that their types
#                      are aligned for it.
#   QoreAOTBatchMemory the memory admission of batch codegen workers: it decides
#                      how many objects are compiled at once, never what they
#                      contain (the objects are the same with any worker count).
#   QoreAOTMethodDispatchReclaim
#                      when the run-time method dispatch cache that AOT code's
#                      by-name calls use frees the entries it replaced
#                      (qore#7459): libqore's own run-time state; qcc emits
#                      calls to the same runtime functions either way.
#   QoreAOTStringRuntime
#                      the runtime functions that AOT code calls for the
#                      canonical <string>::split() and trim() calls: it runs
#                      the calls and emits nothing; their declarations, which
#                      generated code calls, are in JITRuntime.h.
set(_qcc_format_excluded_sources
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTStringRuntime.cpp
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTBatchMemory.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOTMethodDispatchReclaim.h
    ${CMAKE_SOURCE_DIR}/lib/QoreAOTBatchMemory.cpp
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRInterpreter.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRPointerSlot.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIRPrinter.h
    ${CMAKE_SOURCE_DIR}/lib/QoreIRInterpreter.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRInterpreterGivenArgs.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIRPrinter.cpp
)

# The curated list drifts silently: a new codegen file compiles, links and
# works, and only its ABSENCE from the fingerprint is wrong -- with no symptom
# until a consumer somewhere keeps a stale object.  QoreAOTExprNodeRegistry.cpp
# went un-fingerprinted for three months that way, and its 256-entry kind table
# IS the on-disk expression-tree format.  So make the partition total: every
# AOT/IR source is either fingerprinted or explicitly excused, and adding one
# fails the configure until someone decides which.
file(GLOB _qcc_format_audit_sources
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreAOT*.h
    ${CMAKE_SOURCE_DIR}/include/qore/intern/QoreIR*.h
    ${CMAKE_SOURCE_DIR}/lib/QoreAOT*.cpp
    ${CMAKE_SOURCE_DIR}/lib/QoreIR*.cpp
)
set(_qcc_format_unclassified)
foreach(_qcc_format_audit_source IN LISTS _qcc_format_audit_sources)
    if (NOT _qcc_format_audit_source IN_LIST _qcc_format_sources
            AND NOT _qcc_format_audit_source IN_LIST _qcc_format_excluded_sources)
        list(APPEND _qcc_format_unclassified ${_qcc_format_audit_source})
    endif ()
endforeach()
if (_qcc_format_unclassified)
    string(REPLACE ";" "\n  " _qcc_format_unclassified_text
        "${_qcc_format_unclassified}")
    message(FATAL_ERROR
        "AOT/IR sources are neither in _qcc_format_sources nor in "
        "_qcc_format_excluded_sources:\n  ${_qcc_format_unclassified_text}\n"
        "Add each to _qcc_format_sources if it can change what qcc emits or "
        "how an emitted object is read back, otherwise to "
        "_qcc_format_excluded_sources with the reason.")
endif ()

# The same for the sources that decide parse-time choices (type matching, overload scoring) that qcc bakes into its
# objects: a change to one of them must change the fingerprint, or stale qmods are reused (qore#9142)
include(${CMAKE_SOURCE_DIR}/cmake/QoreParseDecisionSources.cmake)
qore_find_common_sources(_qcc_format_in_both _qcc_format_sources _qcc_format_excluded_sources)
if (_qcc_format_in_both)
    message(FATAL_ERROR "in _qcc_format_sources and in _qcc_format_excluded_sources: ${_qcc_format_in_both}")
endif ()
# the excluded sources give no code to an object, whatever they contain
set(QORE_PARSE_DECISION_EXCLUDED_SOURCES ${_qcc_format_excluded_sources})
qore_check_parse_decision_sources(_qcc_parse_decision_missing ${CMAKE_SOURCE_DIR} ${_qcc_format_sources})
if (_qcc_parse_decision_missing)
    string(REPLACE ";" "\n  " _qcc_parse_decision_missing_text "${_qcc_parse_decision_missing}")
    message(FATAL_ERROR
        "Parse-decision sources are not in _qcc_format_sources:\n  ${_qcc_parse_decision_missing_text}\n"
        "qcc bakes the type matching and overload resolution that these files implement into its objects, so a "
        "change to one must change the fingerprint.  Add each to _qcc_format_sources.")
endif ()

# Build settings can alter generated code without changing any source file.
# Keep them in a separate input so the fingerprint also changes when a new
# qcc/libqore build has different code-generation settings.
set(_qcc_format_config ${CMAKE_BINARY_DIR}/qcc-format-config.txt)
set(_qcc_format_config_content "format=1\n")
include(${CMAKE_SOURCE_DIR}/cmake/QoreRecordedBuildFlags.cmake)
foreach(_qcc_format_config_var
        CMAKE_BUILD_TYPE
        CMAKE_CXX_COMPILER_ID
        CMAKE_CXX_COMPILER_VERSION
        CMAKE_CXX_FLAGS
        CMAKE_CXX_FLAGS_DEBUG
        CMAKE_CXX_FLAGS_RELEASE
        CMAKE_CXX_FLAGS_RELWITHDEBINFO
        CMAKE_CXX_FLAGS_MINSIZEREL
        CMAKE_SYSTEM_NAME
        CMAKE_SYSTEM_PROCESSOR
        CMAKE_SIZEOF_VOID_P
        LLVM_PACKAGE_VERSION
        QORE_LLVM_MAJOR_VERSION)
    qore_recorded_build_flags(_qcc_format_config_value "${${_qcc_format_config_var}}")
    string(APPEND _qcc_format_config_content
        "${_qcc_format_config_var}=${_qcc_format_config_value}\n")
endforeach()
if (EXISTS "${_qcc_format_config}")
    file(READ "${_qcc_format_config}" _qcc_format_config_old)
else()
    set(_qcc_format_config_old "")
endif()
if (NOT _qcc_format_config_old STREQUAL _qcc_format_config_content)
    file(WRITE "${_qcc_format_config}" "${_qcc_format_config_content}")
endif()

# The fingerprint names each source with its label, so it also changes when
# this source set itself changes, and every qmod is rebuilt then.
set(_qcc_format_sources_manifest ${CMAKE_BINARY_DIR}/qcc-format-sources.txt)
set(_qcc_format_sources_labels ${CMAKE_BINARY_DIR}/qcc-format-source-labels.txt)
set(_qcc_format_sources_manifest_content "")
set(_qcc_format_sources_labels_content "")
foreach(_qcc_format_source IN LISTS _qcc_format_sources)
    string(APPEND _qcc_format_sources_manifest_content "${_qcc_format_source}\n")
    file(RELATIVE_PATH _qcc_format_source_label "${CMAKE_SOURCE_DIR}" "${_qcc_format_source}")
    string(APPEND _qcc_format_sources_labels_content "${_qcc_format_source_label}\n")
endforeach()
# The functional domains of the builtins (qore#7508): an AOT module records the domains that its code used when it was
# compiled, and loading it into a restricted Program checks that record, so the identity covers the domains of the
# builtins that the qpp-generated sources declare, and a module compiled before a builtin gained a domain is refused
# (see cmake/QoreWriteBuiltinDomainTable.cmake).  The table is written by qcc-format-version, before the fingerprint.
set(_qore_builtin_domain_sources ${CMAKE_BINARY_DIR}/qore-builtin-domain-sources.txt)
set(_qore_builtin_domain_table ${CMAKE_BINARY_DIR}/qore-builtin-domains.txt)
set(_qore_builtin_domain_sources_content "")
foreach(_qore_builtin_domain_qpp IN LISTS _qore_builtin_domain_qpp_src)
    # the source that qore_wrap_qpp_value() generates for it
    get_filename_component(_qore_builtin_domain_name "${_qore_builtin_domain_qpp}" NAME_WE)
    string(APPEND _qore_builtin_domain_sources_content "${CMAKE_BINARY_DIR}/${_qore_builtin_domain_name}.cpp\n")
endforeach()
QORE_WRITE_IF_CHANGED("${_qore_builtin_domain_sources}" "${_qore_builtin_domain_sources_content}")
string(APPEND _qcc_format_sources_manifest_content "${_qore_builtin_domain_table}\n")
string(APPEND _qcc_format_sources_labels_content "@builtin-domains\n")
string(APPEND _qcc_format_sources_manifest_content "${_qcc_format_config}\n")
string(APPEND _qcc_format_sources_labels_content "@build-config\n")
QORE_WRITE_IF_CHANGED("${_qcc_format_sources_labels}" "${_qcc_format_sources_labels_content}")
if (EXISTS "${_qcc_format_sources_manifest}")
    file(READ "${_qcc_format_sources_manifest}" _qcc_format_sources_manifest_old)
else()
    set(_qcc_format_sources_manifest_old "")
endif()
if (NOT _qcc_format_sources_manifest_old STREQUAL _qcc_format_sources_manifest_content)
    file(WRITE "${_qcc_format_sources_manifest}" "${_qcc_format_sources_manifest_content}")
endif()

set(QCC_FORMAT_STAMP ${CMAKE_BINARY_DIR}/qcc-format.stamp)

# The AOT runtime identity of libqore: a digest of the source entries of the qcc format fingerprint above.  qcc
# records it in every AOT module it compiles, and the module loader refuses an AOT module compiled for a different
# identity, so a module compiled by an older libqore cannot run its native code against a runtime whose generated-code
# contract has changed (see cmake/QoreWriteAOTRuntimeIdentity.cmake and design/aot-object-files-and-module-artifacts.md
# "AOT Module Runtime Identity").  Only lib/qore_aot_runtime_identity.cpp includes the header, and the header is only
# rewritten when the identity changes.
#
# The qcc-format-version target writes the fingerprint and then the header in every build, each only when its content
# changes; libqore depends on qore-aot-runtime-identity and every qmod on qcc-format-version, so both are current
# before libqore, qcc or any qmod is built (see qore_aot_runtime_identity_targets() in cmake/QoreMacrosIntern.cmake
# for why no custom command writes them).
set(QORE_AOT_RUNTIME_IDENTITY_HEADER ${CMAKE_BINARY_DIR}/include/qore/intern/qore_aot_runtime_identity.h)
qore_aot_runtime_identity_targets(
    STAMP ${QCC_FORMAT_STAMP}
    INPUT_LIST ${_qcc_format_sources_manifest}
    INPUT_LABELS ${_qcc_format_sources_labels}
    HEADER ${QORE_AOT_RUNTIME_IDENTITY_HEADER}
    DOMAIN_SOURCES ${_qore_builtin_domain_sources}
    DOMAIN_TABLE ${_qore_builtin_domain_table})
# the table is read from the qpp-generated sources
add_dependencies(qcc-format-version QPP_GENERATED_FILES)
add_dependencies(qcc qcc-format-version)

# The builtin API identity of libqore: a digest of the API metadata of its qpp files (qpp --api-metadata: the
# metadata of its builtin classes, functions, constants, hashdecls and enums without documentation), which qcc records
# in every AOT module it compiles; the module loader takes a module recorded with another identity for out of date
# and loads its source instead, or refuses it, as its code can have builtin metadata built in, such as the functional
# domains that a class inherits from a builtin base class (see cmake/QoreWriteBuiltinApiIdentity.cmake and
# design/aot-object-files-and-module-artifacts.md "AOT Module Builtin API Identity", qore#7183).  As for the AOT
# runtime identity, the header is only rewritten when the identity changes, by a target that runs in every build;
# only a change to the API metadata changes it, so every qmod, which depends on the header, is rebuilt only then.
set(QORE_BUILTIN_API_IDENTITY_HEADER ${CMAKE_BINARY_DIR}/include/qore/intern/qore_builtin_api_identity.h)
set(_qore_builtin_api_files ${CMAKE_BINARY_DIR}/qore-builtin-api-files.txt)
string(REPLACE ";" "\n" _qore_builtin_api_files_content "${QPP_API_SRC}")
string(APPEND _qore_builtin_api_files_content "\n")
if (EXISTS "${_qore_builtin_api_files}")
    file(READ "${_qore_builtin_api_files}" _qore_builtin_api_files_old)
else()
    set(_qore_builtin_api_files_old "")
endif()
if (NOT _qore_builtin_api_files_old STREQUAL _qore_builtin_api_files_content)
    file(WRITE "${_qore_builtin_api_files}" "${_qore_builtin_api_files_content}")
endif()
# it runs in every build, and touches a stamp after the script, from which run_tests.sh tells whether the build has a
# change of the script (qore#7902); keep the touched stamp out of BYPRODUCTS so Ninja implementations with per-edge
# restat (such as Alpine's samurai) do not treat it as updating the identity header on an unchanged build (qore#9394)
add_custom_target(qore-builtin-api-identity
    COMMAND ${CMAKE_COMMAND}
        -DINPUT_LIST=${_qore_builtin_api_files}
        -DOUTPUT=${QORE_BUILTIN_API_IDENTITY_HEADER}
        -P ${CMAKE_SOURCE_DIR}/cmake/QoreWriteBuiltinApiIdentity.cmake
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/CMakeFiles/qore-builtin-api-identity.stamp
    BYPRODUCTS ${QORE_BUILTIN_API_IDENTITY_HEADER}
    COMMENT "Checking the builtin API identity"
    VERBATIM
)
# the API metadata files are written by the qpp commands of QPP_GENERATED_FILES; the target names none of them in its
# DEPENDS, as the Makefile generators would give it its own copy of the qpp rules, which could run at the same time as
# those of QPP_GENERATED_FILES or before qpp is built
add_dependencies(qore-builtin-api-identity QPP_GENERATED_FILES)
add_dependencies(qore-aot-runtime-identity qore-builtin-api-identity)
add_dependencies(qcc qore-builtin-api-identity)
set_source_files_properties(${CMAKE_SOURCE_DIR}/lib/qore_aot_runtime_identity.cpp
    PROPERTIES OBJECT_DEPENDS "${QORE_AOT_RUNTIME_IDENTITY_HEADER};${QORE_BUILTIN_API_IDENTITY_HEADER}")

set(QCC_FORMAT_SOURCE_QMOD_CLEAN_STAMP ${CMAKE_BINARY_DIR}/qcc-format-source-qmod-clean.stamp)
add_custom_command(
    OUTPUT ${QCC_FORMAT_SOURCE_QMOD_CLEAN_STAMP}
    COMMAND ${CMAKE_COMMAND}
        -DQORE_SOURCE_QLIB_DIR=${CMAKE_SOURCE_DIR}/qlib
        -DQORE_BUILD_QMOD_DIR=${CMAKE_BINARY_DIR}/qlib-qmod
        -P ${CMAKE_SOURCE_DIR}/cmake/RemoveSourceQmodSymlinks.cmake
    COMMAND ${CMAKE_COMMAND} -E touch ${QCC_FORMAT_SOURCE_QMOD_CLEAN_STAMP}
    DEPENDS ${QCC_FORMAT_STAMP} ${CMAKE_SOURCE_DIR}/cmake/RemoveSourceQmodSymlinks.cmake
        ${CMAKE_SOURCE_DIR}/cmake/QoreQmodPathUtils.cmake
    COMMENT "Removing stale source qmod symlinks after qcc format changes"
    VERBATIM
)
add_custom_target(qcc-format-source-qmod-clean DEPENDS ${QCC_FORMAT_SOURCE_QMOD_CLEAN_STAMP})
# the stamp is a byproduct of the qcc-format-version target: only CMake 3.16 and later add the target dependency for a
# byproduct named in DEPENDS by themselves, and the build requires 3.14
add_dependencies(qcc-format-source-qmod-clean qcc-format-version)

# qore and qcc must find the libqore installed beside them, also after cmake --install --prefix.
# An explicitly absolute destination stays fixed when the prefix changes.
set(_qore_executable_rpath "${CMAKE_INSTALL_FULL_LIBDIR}")
if (NOT IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}" AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}"
        AND (APPLE OR CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF"))
    file(RELATIVE_PATH _qore_relative_libdir "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
    if (APPLE)
        set(_qore_executable_rpath "@loader_path")
    else()
        set(_qore_executable_rpath "$ORIGIN")
    endif()
    if (NOT _qore_relative_libdir STREQUAL "")
        string(APPEND _qore_executable_rpath "/${_qore_relative_libdir}")
    endif()
endif()
set_target_properties(qore qcc PROPERTIES INSTALL_RPATH "${_qore_executable_rpath}")

# configuration files
# Qore::CFLAGS names the flags libqore was compiled with.  CMake passes the macOS deployment target to every
# compile on its own rather than through CMAKE_CXX_FLAGS, and it defaults it to the host's version when the SDK is
# newer, while a compiler driver given no target follows the SDK.  A program compiled with CMAKE_CXX_FLAGS alone
# then targets an older macOS than libqore and the linker warns about it, so the target is named here too.
set(QORE_LIB_CFLAGS_VALUE "${CMAKE_CXX_FLAGS}")
if (APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
    string(APPEND QORE_LIB_CFLAGS_VALUE " -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
include(cmake/QoreRecordedCFlags.cmake)
qore_record_cflags(QORE_LIB_CFLAGS_VALUE "${QORE_LIB_CFLAGS_VALUE}")
# the build type and its flags, which get_qore_library_info() reports with the compiler version: they decide the frame
# sizes of the library (see examples/test/qore/stack/recursion-frame-budget.qtest)
qore_record_cflags(QORE_LIB_BUILD_TYPE_CFLAGS_VALUE "${_qore_lib_build_type_flags}")
if (SINGLE_COMPILATION_UNIT AND SINGLE_COMPILATION_UNIT_CHUNKS EQUAL 1)
    set(QORE_LIB_SINGLE_COMPILATION_UNIT_VALUE 1)
else()
    set(QORE_LIB_SINGLE_COMPILATION_UNIT_VALUE 0)
endif()
message(STATUS "Generating unix-config.h")
configure_file(${CMAKE_SOURCE_DIR}/cmake/unix-config.h.cmake
               ${CMAKE_BINARY_DIR}/include/qore/intern/unix-config.h)
message(STATUS "Generating qore-version.h")
configure_file(${CMAKE_SOURCE_DIR}/cmake/qore-version.h.cmake
               ${CMAKE_BINARY_DIR}/include/qore/qore-version.h)
message(STATUS "Generating QoreConfigVersion.cmake")
configure_file(${CMAKE_SOURCE_DIR}/cmake/QoreConfigVersion.cmake.in
               ${CMAKE_BINARY_DIR}/cmake/QoreConfigVersion.cmake @ONLY)
message(STATUS "Generating QoreConfig.cmake")
include(${CMAKE_SOURCE_DIR}/cmake/QoreConfigurePackage.cmake)
qore_configure_package_configs()
message(STATUS "Generating qore.pc")
configure_file(${CMAKE_SOURCE_DIR}/qore.pc.in
               ${CMAKE_BINARY_DIR}/qore.pc @ONLY)

# prepare dist target
qore_dist(${VERSION})

# prepare installation targets
install(PROGRAMS ${QORE_BIN_FILES}
        DESTINATION ${CMAKE_INSTALL_BINDIR}
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})

install(TARGETS qore qcc qpp libqore
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
            COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
# the install marker beside the library (see QORE_INSTALL_MARKER_NAME above; packages ship it with libqore); not on
# Windows, where the library does not relocate
if (NOT WIN32)
    install(FILES ${CMAKE_BINARY_DIR}/cmake/install/qore-install-marker
            DESTINATION ${CMAKE_INSTALL_LIBDIR}
            RENAME ${QORE_INSTALL_MARKER_NAME}
            COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
endif()
install(FILES ${QCC_FORMAT_STAMP}
        DESTINATION ${CMAKE_INSTALL_BINDIR}
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
#install(TARGETS qore qpp qr libqore
#        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
#        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${CMAKE_BINARY_DIR}/cmake/install/QoreConfig.cmake ${CMAKE_BINARY_DIR}/cmake/QoreConfigVersion.cmake cmake/QoreMacros.cmake cmake/QoreEnsureDepfile.cmake cmake/QoreOptionalModuleStamp.cmake cmake/QoreQmodSourceCheck.cmake cmake/QoreWriteContentDigest.cmake cmake/QoreWriteQccRuntimeStamp.cmake cmake/QoreWriteSourceContentDigests.cmake cmake/QoreReconcileCatalogInstall.cmake cmake/QoreRemoveStaleModuleApiFiles.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Qore
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
install(PROGRAMS tools/qore-qo-incremental tools/qore-qo-source-order
    tools/qore-qo-source-parse-defines tools/qore-qo-batch-bootstrap
    tools/qore-qo-incremental-plan tools/qore-qo-prune tools/qore-qo-lock
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Qore
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
install(FILES ${CMAKE_BINARY_DIR}/qore.pc
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
install(DIRECTORY include/qore
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP}
        PATTERN intern EXCLUDE
        PATTERN minitest.hpp EXCLUDE
        PATTERN macros-none.h EXCLUDE
        PATTERN hash_map_include.h EXCLUDE
        PATTERN slist_include.h EXCLUDE
        PATTERN qore-version.h EXCLUDE)
install(FILES ${CMAKE_BINARY_DIR}/include/qore/qore-version.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/qore
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
install(DIRECTORY contrib/editors
        DESTINATION ${CMAKE_INSTALL_DATADIR}/qore
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP}
        USE_SOURCE_PERMISSIONS)
file(GLOB QORE_MAN_PAGES man/*.1)
install(FILES ${QORE_MAN_PAGES}
        DESTINATION ${CMAKE_INSTALL_MANDIR}/man1
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
install(FILES
            doxygen/Doxyfile.in
            doxygen/qore-logo-55x200.png
            doxygen/qore-logo-55x151-white.png
            doxygen/dox_qore.css
            doxygen/DataProvider-Full.svg
            doxygen/elastic-logo.svg
            doxygen/Haltian-EmpathicBuilding.svg
            doxygen/SqlUtil-Full.svg
            doxygen/Qore-Q.ico
            doxygen/header_template.html
            doxygen/footer_template.html
        DESTINATION ${CMAKE_INSTALL_DATADIR}/qore
        COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})

# prepare documentation targets
find_package(Doxygen)
if (DOXYGEN_FOUND)
    # External module documentation needs the language reference index, without
    # installing the complete HTML documentation. It exists after building docs.
    install(FILES ${CMAKE_BINARY_DIR}/qore.tag
            DESTINATION ${CMAKE_INSTALL_DATADIR}/qore
            OPTIONAL COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
    # documentation
    configure_file(${CMAKE_SOURCE_DIR}/doxygen/footer_template.html ${CMAKE_BINARY_DIR}/doxygen/footer_template.html @ONLY)
    add_custom_target(docs COMMENT "Generating API documentation")

    # doc generators
    qore_wrap_dox(QORE_DOX_SRC ${QORE_DOX_TMPL_SRC})
    add_custom_target(QORE_DOX_FILES DEPENDS ${QORE_DOX_SRC})
    add_dependencies(QORE_DOX_FILES qpp)

    _qore_doxygen_paths(QORE_DOX_SRC_STRING ${QORE_DOX_SRC})
    _qore_doxygen_paths(QPP_DOX_SRC_STRING ${QPP_DOX_SRC})

    add_dependencies(libqore QORE_DOX_FILES)

    # the DOT_BATCH_SIZE line of the Doxyfile templates (qore#9010)
    _qore_doxygen_dot_batch(QORE_DOXYGEN_DOT_BATCH)

    # library
    message(STATUS "Preparing Doxyfile for library")
    configure_file(${CMAKE_SOURCE_DIR}/doxygen/lib/Doxyfile.in ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lib @ONLY)
    add_custom_target(docs-lib
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/docs/library/html
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lib
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/library/html/*.html ${CMAKE_BINARY_DIR}/docs/library/html/*.js
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/library/html/search/*.html ${CMAKE_BINARY_DIR}/docs/library/html/search/*.js
        COMMENT "Generating API documentation with Doxygen for: lib"
        VERBATIM
    )
    add_dependencies(docs-lib qore)
    add_dependencies(docs docs-lib)

    # the language release notes must keep the structure described in design/release-notes.md; the check is also
    # run by the check-module-release-notes CI job, so it is optional here when Python is not available
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if (Python3_Interpreter_FOUND)
        set(QORE_DOC_PRUNE_SEARCH ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/doxygen/prune-module-search.py")
        # Doxygen drops a class without an error when it misreads its documentation comment: each lang docs run fails
        # when a class, hashdecl, enum or group of its *.dox.h input is not in the HTML output.  Doxygen never removes a
        # file, so each run empties its HTML directory first: a page of an earlier run would hide the dropped class, and
        # be published
        set(QORE_DOC_CHECK_DECLARATIONS COMMAND ${Python3_EXECUTABLE} -I
            ${CMAKE_SOURCE_DIR}/doxygen/check-rendered-refs.py ${CMAKE_BINARY_DIR}/docs/lang/html --doxyfile)
        set(QORE_DOC_CHECK_DECLARATIONS_INITIAL ${QORE_DOC_CHECK_DECLARATIONS}
            ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.initial)
        set(QORE_DOC_CHECK_DECLARATIONS_FINAL ${QORE_DOC_CHECK_DECLARATIONS}
            ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.final)
        add_custom_target(check-release-notes
            COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/doxygen/check-release-notes.py
            COMMENT "Checking the structure of the language release notes"
            VERBATIM
        )
    endif()

    # lang - two-pass build:
    # 1. docs-lang: builds with empty TAGFILES, generates qore.tag for modules to use
    # 2. docs-lang-final: rebuilds after modules are built, with module tagfiles for cross-referencing
    message(STATUS "Preparing Doxyfile for lang (initial pass, without module tags)")
    set(QORE_LANG_DOC_TAGFILES "" CACHE INTERNAL "Module tag files for lang docs cross-referencing")
    set(QORE_LANG_DOC_PREDEFINED "" CACHE INTERNAL "Preprocessor definitions for lang docs (initial pass)")
    set(QORE_LANG_DOC_SECTIONS "" CACHE INTERNAL "Enabled sections for lang docs (initial pass)")
    configure_file(${CMAKE_SOURCE_DIR}/doxygen/lang/Doxyfile.in ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.initial @ONLY)
    # Suppress doc error warnings in initial pass (no module TAGFILES available yet)
    file(APPEND ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.initial "\n# Suppress warnings for initial pass (no module TAGFILES available)\nWARN_IF_DOC_ERROR = NO\n")
    add_custom_target(docs-lang
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.initial
        ${QORE_DOC_CHECK_DECLARATIONS_INITIAL}
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/*.js
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.js
        DEPENDS QORE_DOX_FILES QPP_GENERATED_FILES
        COMMENT "Generating API documentation with Doxygen for: lang (initial pass)"
        VERBATIM
    )
    # qdx and qjar load the binary modules in QORE_DOC_TOOL_MODULES (see QoreMacros.cmake):
    # they must be built first, and neither tool may race a module relink.
    add_dependencies(docs-lang qore ${QORE_DOC_TOOL_MODULES})
    if (TARGET check-release-notes)
        add_dependencies(docs-lang check-release-notes)
    endif()
    # C++ API documentation links to core language types and execution-mode sections.
    add_dependencies(docs-lib docs-lang)
    # docs will depend on docs-lang-final, not docs-lang (added after modules are defined)
endif (DOXYGEN_FOUND)

add_custom_target(install-docs
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_BINARY_DIR}/docs/ ${CMAKE_INSTALL_PREFIX}/share/doc/qore
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/docs
    COMMENT "Installing API documentation to: ${CMAKE_INSTALL_PREFIX}/share/doc/qore"
    VERBATIM
)
if (DOXYGEN_FOUND)
    add_dependencies(install-docs docs)
endif (DOXYGEN_FOUND)
# end of documentation

# test modules for the module C++ API mechanism; built but never installed
add_subdirectory(examples/test/module-cpp-api)

# test module owning a Program with static storage duration; built but never installed
add_subdirectory(examples/test/module-static-program)

# the API metadata directory (.meta.json files for the language server); defined before the binary modules, whose
# qore_install_qpp_metadata() call installs nothing without it
set(QORE_METADATA_DIR ${CMAKE_INSTALL_DATADIR}/qore/metadata)

# astparser module
add_subdirectory(modules/astparser)
# avro module
add_subdirectory(modules/avro)
# test module consuming the avro C++ API; built but never installed
add_subdirectory(examples/test/modules/avro/cpp-api)
# reflection module
add_subdirectory(modules/reflection)
# logger module
add_subdirectory(modules/logger_bin)
# linenoise module
add_subdirectory(modules/linenoise)

# mock DBI driver for the test suite; not installed
add_subdirectory(modules/dbi_test)
# i18n module
add_subdirectory(modules/i18n)
# json module
add_subdirectory(modules/json)

# YAML is required by bundled schema providers, streaming modules and debugger tools.
add_subdirectory(modules/yaml)
# krb5 module
add_subdirectory(modules/krb5)
# mongodb module (optional, requires libmongoc)
# Try pkg-config first (more reliable, avoids broken cmake configs on some distros)
# mongo-c-driver 2.x renamed pkg-config files: libmongoc-1.0 -> mongoc2
set(MONGOC_FOUND FALSE)
find_package(PkgConfig QUIET)
if (PkgConfig_FOUND)
    pkg_check_modules(MONGOC QUIET mongoc2)
    if (NOT MONGOC_FOUND)
        pkg_check_modules(MONGOC QUIET libmongoc-1.0)
    endif()
endif()
if (NOT MONGOC_FOUND)
    # Fall back to cmake config (may fail on distros with broken static lib references)
    # mongo-c-driver 2.x: package "mongoc", 1.x: package "mongoc-1.0"
    find_package(mongoc QUIET)
    if (mongoc_FOUND)
        set(MONGOC_FOUND TRUE)
    else()
        find_package(mongoc-1.0 QUIET)
        if (mongoc-1.0_FOUND)
            set(MONGOC_FOUND TRUE)
        endif()
    endif()
endif()
if (MONGOC_FOUND)
    add_subdirectory(modules/mongodb)
else()
    message(STATUS "libmongoc not found - mongodb module will not be built")
endif()
# ml module (requires Eigen3 >= 3.4; also accepts Eigen 5.x)
# Try with version constraint first (works for Eigen 3.4.x), then without (for Eigen 5.x
# whose Eigen3ConfigVersion.cmake uses range-based checking that rejects bare "3.4")
find_package(Eigen3 3.4 QUIET NO_MODULE)
if (NOT Eigen3_FOUND)
    find_package(Eigen3 REQUIRED NO_MODULE)
    if (Eigen3_FOUND AND Eigen3_VERSION VERSION_LESS "3.4")
        message(FATAL_ERROR "Eigen3 >= 3.4 is required, found ${Eigen3_VERSION}")
    endif()
endif()
add_subdirectory(modules/ml)
add_subdirectory(modules/tokenizer)
add_subdirectory(modules/ocr)
add_subdirectory(modules/dataframe)
add_subdirectory(modules/sshutil)
# protobuf module (requires libprotobuf and google/protobuf/compiler/importer.h)
# Try MODULE mode first (CMake's FindProtobuf) — avoids broken CONFIG files
# (e.g., MacPorts protobuf-targets-macports.cmake referencing missing upb targets)
find_package(Protobuf MODULE QUIET)
if (NOT Protobuf_FOUND)
    find_package(Protobuf CONFIG QUIET)
endif()
if (Protobuf_FOUND)
    set(_qore_protobuf_hints ${Protobuf_INCLUDE_DIRS} ${Protobuf_INCLUDE_DIR})
    if (TARGET protobuf::libprotobuf)
        get_target_property(_qore_protobuf_iface_inc protobuf::libprotobuf INTERFACE_INCLUDE_DIRECTORIES)
        if (_qore_protobuf_iface_inc)
            list(APPEND _qore_protobuf_hints ${_qore_protobuf_iface_inc})
        endif()
    endif()
    # QoreProtobufSchema.h includes google/protobuf/compiler/importer.h, which Debian/Ubuntu ship in
    # libprotoc-dev rather than libprotobuf-dev.
    find_path(PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR
        NAMES google/protobuf/compiler/importer.h
        HINTS ${_qore_protobuf_hints}
    )
    if (PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR)
        add_subdirectory(modules/protobuf)
    else()
        message(STATUS "google/protobuf/compiler/importer.h not found (install libprotoc-dev on Debian/Ubuntu or protobuf-devel on Fedora/RHEL/openSUSE) - protobuf module will NOT be built")
    endif()
else()
    # an include directory that an earlier configuration found does not count without the library
    unset(PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR CACHE)
    message(STATUS "libprotobuf not found (install libprotobuf-dev and libprotoc-dev on Debian/Ubuntu or protobuf-devel on Fedora/RHEL/openSUSE) - protobuf module will NOT be built")
endif()

if (UNIX)
    add_custom_target(plugin-type-verify-dataframe
        COMMAND ${CMAKE_COMMAND} -E env
            "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}:$ENV{LD_LIBRARY_PATH}"
            "$<TARGET_FILE:qore-ir-plugin-registry-smoke>"
        COMMAND "${CMAKE_SOURCE_DIR}/tools/plugin-type-verify.sh"
            --build-dir "${CMAKE_BINARY_DIR}"
            --qore-bin "$<TARGET_FILE:qore>"
            --module dataframe
            --qtest "${CMAKE_SOURCE_DIR}/modules/dataframe/test/dataframe.qtest"
            --exec-modes ast,ir,jit,tiered
            --skip-internal-smoke
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        DEPENDS qore qore-ir-plugin-registry-smoke reflection dataframe
        COMMENT "Verifying plugin type support with dataframe"
        VERBATIM
    )
    add_custom_target(plugin-type-verify DEPENDS plugin-type-verify-dataframe)
endif()

# HACK: we need to simulate QORE_USER_MODULES_DIR as the versioned one
#       for qore core qlib modules.
# NOTE: anything below will be installed into versioned dirs!
# relative to the install prefix (qore#7849)
set(QORE_USER_MODULES_DIR ${QORE_INSTALL_USER_MODULE_VER_DIR})
set(QORE_AOT_MODULES_DIR ${QORE_INSTALL_MODULE_VER_DIR})
# modules must go after docs target - it's depending on it

# qlib modules + their documentation
# ---
# modules here are divided to groups in the order of dependence
# and then sorted alphabetically inside the groups

# metadata extraction for qlib modules (uses build-tree qore + astparser)
# QM metadata extraction needs the json binary module (via QoreApiMetadata), which is built
# from this tree -- see modules/json.  It is on QORE_QM_METADATA_MODULE_DIRS below so the
# build-tree qore can load it, and in QORE_AOT_BINARY_MODULE_TARGETS so it is always built
# before any metadata scan runs; both are made from the modules that QORE_BINARY_MODULE_QORE()
# records.  Metadata extraction is therefore unconditional; it no longer
# depends on a compatible qore+json pair already being installed on the build host.
set(QORE_EXECUTABLE ${CMAKE_BINARY_DIR}/qore)
set(QORE_QM_METADATA_EXECUTABLE ${CMAKE_SOURCE_DIR}/bin/qore-extract-qm-metadata)
set(QORE_QM_METADATA_SUBDIR core-qlib)
# the build directories of the in-tree binary modules, which QORE_BINARY_MODULE_QORE() records as the modules are
# declared above, so that a new module is on the module path of the metadata extraction without a list to keep in sync
get_property(QORE_QM_METADATA_MODULE_DIRS GLOBAL PROPERTY QORE_INTREE_BINARY_MODULE_DIRS)
qore_build_module_env(QORE_QM_METADATA_ENV ${QORE_QM_METADATA_MODULE_DIRS} "${CMAKE_SOURCE_DIR}/qlib")
list(APPEND QORE_QM_METADATA_ENV "QORE_INCLUDE_DIR=" "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}")
# every in-tree binary module (QORE_BINARY_MODULE_QORE()) installs its qmod with the qore-bootstrap component, so the
# qore-bootstrap target builds each of them; the list is recorded as the modules are declared above, so a new module
# cannot be left out (a module missing from a list kept by hand failed only at install time: "file INSTALL cannot find
# ...-api-<x>.qmod")
get_property(QORE_AOT_BINARY_MODULE_TARGETS GLOBAL PROPERTY QORE_INTREE_BINARY_MODULE_TARGETS)
set(QORE_QM_METADATA_DEPENDS qore ${QORE_AOT_BINARY_MODULE_TARGETS})

# QM metadata extraction is unconditional: json is built from this tree and is guaranteed to
# exist before any metadata scan runs (QORE_QM_METADATA_DEPENDS above).  This replaces a probe
# that ran an *installed* qore against an *installed* json and compared its module API against
# this source tree, silently disabling metadata for the whole build on any mismatch -- a
# bootstrap cycle that made a from-scratch build unable to produce metadata at all.  QORE_METADATA_DIR is set
# above, before the binary modules.

# The qore of this build's install prefix probes below the *external* binary modules whose availability changes qlib
# AOT output, when it is of this version and has this configuration's module directories; it is selected at every
# configure, never from PATH or a cache (cmake/QoreAotProbeInterpreter.cmake), and the probe degrades gracefully when
# the prefix has no such qore yet.  A cache of an earlier configure can hold the qore that find_program() found then.
unset(_qore_exe CACHE)
include(QoreAotProbeInterpreter)
if (QORE_BUILD_EXTERNAL_MODULE_DIRS)
    qore_aot_probe_interpreter(_qore_exe _qore_exe_origin)
else()
    set(_qore_exe "")
    set(_qore_exe_origin "none: the probe is disabled without external module directories")
endif()
message(STATUS "AOT external module probe: ${_qore_exe_origin}")
file(WRITE ${CMAKE_BINARY_DIR}/qore-aot-probe-origin.txt "${_qore_exe_origin}\n")
unset(_qore_exe_origin)

# Probe external binary modules whose availability at AOT-compile time
# changes qlib qmod output (via %try-module / %ifdef No<Name> branches in
# the qlib sources).  Record the probe results in a stamp file; the AOT
# rules in QORE_USER_MODULE_AOT_RULES depend on this stamp so re-running
# cmake after installing or removing one of these modules forces a
# re-AOT, instead of leaving stale qmods on disk with the wrong
# %ifdef branch baked in.
#
# `configure_file ... COPYONLY` only touches the destination when the
# content changes -- so qmods don't rebuild on every cmake run, only
# when the probe set actually changes.
#
# The list is every module that a qlib source loads with %try-module, less the binary modules of this tree (built
# before the qmods) and the qlib modules, so that the stamp records the availability and API version of each of them
# (grpc and zip were missing, #9463).  A module that appears after a qmod was compiled without it is handled by each
# qmod's own optional-module stamp, checked by every build (cmake/QoreOptionalModuleStamp.cmake, qore#6145), so the
# qmods are compiled again on the next build of this tree after the module is installed.
# examples/test/cmake/test_aot_probe_modules.py derives the set from the qlib sources and fails when this list differs
# from it.
set(_qore_aot_probe_modules xml uuid msgpack process imagemagick sysconf oracle grpc zip)
set(_qore_aot_probe_content "")
if(NOT QORE_BUILD_EXTERNAL_MODULE_DIRS)
    foreach(_pm ${_qore_aot_probe_modules})
        string(APPEND _qore_aot_probe_content "${_pm}=disabled\n")
    endforeach()
elseif(_qore_exe)
    qore_build_module_env(_qore_probe_env)
    foreach(_pm ${_qore_aot_probe_modules})
        # The probe searches the external module directories that the AOT compile searches (QORE_QM_METADATA_ENV)
        # and not those of the environment cmake runs in, so that it records the modules the qmods are compiled with.
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E env ${QORE_AOT_PROBE_ENV_UNSET} ${_qore_probe_env}
                "${_qore_exe}" -l ${_pm} -ne
                "printf(\"%d.%d\", get_module_hash().${_pm}.api_major, get_module_hash().${_pm}.api_minor);"
            RESULT_VARIABLE _pm_rc
            OUTPUT_VARIABLE _pm_api
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_pm_rc EQUAL 0 AND NOT "${_pm_api}" STREQUAL "")
            string(APPEND _qore_aot_probe_content "${_pm}=${_pm_api}\n")
        else()
            string(APPEND _qore_aot_probe_content "${_pm}=missing\n")
        endif()
    endforeach()
    unset(_pm_rc)
    unset(_pm_api)
else()
    foreach(_pm ${_qore_aot_probe_modules})
        string(APPEND _qore_aot_probe_content "${_pm}=no-qore-yet\n")
    endforeach()
endif()
set(QORE_AOT_PROBE_STAMP ${CMAKE_BINARY_DIR}/qore-aot-probe.stamp)
file(WRITE ${CMAKE_BINARY_DIR}/qore-aot-probe.stamp.in "${_qore_aot_probe_content}")
configure_file(
    ${CMAKE_BINARY_DIR}/qore-aot-probe.stamp.in
    ${QORE_AOT_PROBE_STAMP}
    COPYONLY)
unset(_qore_aot_probe_modules)
unset(_qore_aot_probe_content)
unset(_qore_exe)

# The qmod build cache (design/qmod-build-cache.md): with QORE_QMOD_CACHE_DIR set, every qmod of this tree is looked up
# in a content-addressed cache in that directory before qcc compiles it, and what qcc writes is stored there; the
# loader's standard module directories are where an optional module that was unavailable could appear.  Empty (the
# default): no cache, and the qmod rules are unchanged.
set(QORE_QMOD_CACHE_DIR "" CACHE PATH "Directory of the qmod build cache (empty: no cache)")
set(QORE_QMOD_CACHE_READ_DIRS "" CACHE STRING
    "Directories of qmod build caches of a more trusted level, read after QORE_QMOD_CACHE_DIR and never written to")
if (QORE_BUILD_AOT_MODULES)
    QORE_QMOD_CACHE_SETUP(${MODULE_VER_DIR} ${USER_MODULE_VER_DIR} ${MODULE_DIR} ${USER_MODULE_DIR})
endif()

# base modules
qore_user_module("qlib/DatasourceProvider.qm")
qore_user_module("qlib/DebugUtil.qm")
qore_user_module("qlib/FsUtil.qm")
qore_user_module("qlib/HttpStreamClient.qm")
qore_user_module("qlib/ParseOptions.qm")
qore_user_module("qlib/ProducerClose.qm")
qore_user_module("qlib/Qdx.qm")
qore_user_module("qlib/Qorize.qm")
qore_user_module("qlib/SandboxPublication.qm")
set(QORE_DOC_EXTRA_MODULES_QoreHistory QoreRepl linenoise)
qore_user_module("qlib/QoreHistory")
qore_user_module("qlib/QoreRepl")
set(QORE_DOC_EXTRA_MODULES_Util CommandLineValues HttpClientIo)
qore_user_module("qlib/Util.qm")
qore_user_module("qlib/ValueMask.qm")
set(QORE_DOC_EXTRA_MODULES_WebSocketUtil HttpServer WebSocketClient WebSocketHandler)
qore_user_module("qlib/WebSocketUtil.qm")
qore_user_module("qlib/MapperUtil.qm")
qore_user_module("qlib/QoreApiMetadata")
qore_user_module("qlib/QoreCodeCompletion")
qore_user_module("qlib/QoreCodeFormat")
qore_user_module("qlib/QLS")

# base 2 modules
set(QORE_DOC_EXTRA_MODULES_FileLocationHandler HttpClientIo RestClient RestClientIo)
qore_user_module("qlib/FileLocationHandler")
qore_user_module("qlib/Charts.qm")
qore_user_module("qlib/Diff.qm")
qore_user_module("qlib/WorkCalendar.qm")
set(QORE_DOC_EXTRA_MODULES_Logger ConnectionProvider RestClient logger_bin)
qore_user_module("qlib/Logger.qm")
qore_user_module("qlib/LoggerSemanticSearch")
set(QORE_DOC_EXTRA_MODULES_ProviderIndexUtil DataProvider ProviderIndex)
qore_user_module("qlib/ProviderIndexUtil")
qore_user_module("qlib/Krb5Util")
qore_user_module("qlib/Mime.qm")
qore_user_module("qlib/PropertyGen.qm")
qore_user_module("qlib/QUnit.qm")
qore_user_module("qlib/TextWrap.qm")
qore_user_module("qlib/CommandLineValues.qm")
qore_user_module("qlib/EdifactUtil")
qore_user_module("qlib/Hl7v2Util" "hl7v2-logo.svg")
qore_user_module("qlib/MllpUtil")

# base 3 modules
set(QORE_DOC_EXTRA_MODULES_DataProvider DpqlWebSocket RestClientIo)
qore_user_module("qlib/DataProvider" "../../doxygen/DataProvider-Full.svg;Qore-Q-square.svg")
qore_user_module("qlib/Obligations.qm")
set(QORE_DOC_EXTRA_MODULES_AvroUtil avro)
qore_user_module("qlib/AvroUtil.qm")
qore_user_module("qlib/DataProviderML" "ml-logo.svg")
qore_user_module("qlib/DataProviderDataFrame")
qore_user_module("qlib/QoreModelRegistry")
# QoreOnnxExport, Connect and ConnectDataProvider (see below) require the protobuf module, which is built only if this
# directory is found: without it, they could not be compiled, documented or loaded, so they are not built or installed
if (PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR)
    qore_user_module("qlib/QoreOnnxExport")
else()
    message(STATUS "protobuf module not built - QoreOnnxExport, Connect and ConnectDataProvider will not be built")
endif()
set(QORE_DOC_EXTRA_MODULES_QoreOnnxTools QoreModelRegistry)
qore_user_module("qlib/QoreOnnxTools")
qore_user_module("qlib/QoreMLUtils")
qore_user_module("qlib/QoreTokenizerUtils")
qore_user_module("qlib/QoreCrypto")
set(QORE_DOC_EXTRA_MODULES_QoreLlmTypes DataProvider GeminiRestClient QoreLlmUtils)
qore_user_module("qlib/QoreLlmTypes.qm")
set(QORE_DOC_EXTRA_MODULES_QoreLlmUtils
    AnthropicRestClient
    AzureOpenAiRestClient
    BedrockRestClient
    CohereRestClient
    DeepSeekRestClient
    FireworksRestClient
    GeminiRestClient
    GrokRestClient
    GroqRestClient
    MistralRestClient
    OllamaRestClient
    OpenAiRestClient
    PerplexityRestClient
    QoreGuardrails
    SGLangRestClient
    TogetherRestClient
    VertexAiRestClient)
qore_user_module("qlib/QoreLlmUtils")
qore_user_module("qlib/QoreStructuredExtraction")
qore_user_module("qlib/QoreGuardrails")
qore_user_module("qlib/QoreOcrUtils")
qore_user_module("qlib/QoreVisionExtraction")
qore_user_module("qlib/QoreAgentStrategies")
set(QORE_DOC_EXTRA_MODULES_QoreRagTypes
    DataProvider
    QoreLlmTypes
    QoreRagUtils
    QoreTokenizerUtils
    RestClientIo
    VoyageRestClient)
qore_user_module("qlib/QoreRagTypes.qm")
set(QORE_DOC_EXTRA_MODULES_QoreRagUtils
    OpenAiRestClient
    VoyageRestClient
    SGLangRestClient
    GeminiRestClient
    BgeM3RestClient
    PgsqlSqlUtilBase)
qore_user_module("qlib/QoreRagUtils")
qore_user_module("qlib/QoreAsyncJobUtils.qm")
set(QORE_DOC_EXTRA_MODULES_QoreSpeechUtils QoreRagUtils)
qore_user_module("qlib/QoreSpeechUtils.qm")
set(QORE_DOC_EXTRA_MODULES_QoreMediaUtils QoreRagUtils QoreSpeechUtils)
qore_user_module("qlib/QoreMediaUtils.qm")
qore_user_module("qlib/DpqlWebSocket")
set(QORE_DOC_EXTRA_MODULES_DebugProgramControl DebugCmdLine)
qore_user_module("qlib/DebugProgramControl.qm")
set(QORE_DOC_EXTRA_MODULES_HttpUtil HttpClientIo HttpServerUtil)
qore_user_module("qlib/HttpUtil.qm")
qore_user_module("qlib/LineCoverage.qm")
set(QORE_DOC_EXTRA_MODULES_HttpServerUtil
    DataStreamUtil
    HttpServer
    JsonRpcHandler
    RestClient
    RestHandler
    ServerSentEventHandler
    WebSocketHandler
    WebUtil
    YamlRpcHandler)
qore_user_module("qlib/HttpServerUtil.qm")
set(QORE_DOC_EXTRA_MODULES_MailMessage Pop3Client SmtpClient)
qore_user_module("qlib/MailMessage.qm")

# base 4 modules
qore_user_module("qlib/AsyncSocketIo")
qore_user_module("qlib/FilePoller.qm")
qore_user_module("qlib/FileDataProvider" "file-logo-white.svg;file-logo-black.svg")
qore_user_module("qlib/FtpClientDataProvider" "ftp-logo-white.svg;ftp-logo-black.svg")
qore_user_module("qlib/HttpClientDataProvider")
set(QORE_DOC_EXTRA_MODULES_ServerSentEventHandler HttpServer)
qore_user_module("qlib/ServerSentEventHandler")
set(QORE_DOC_EXTRA_MODULES_SqlUtil
    BulkSqlUtil
    ConnectionProvider
    DbDataProvider
    FreetdsSqlUtil
    MysqlSqlUtil
    OdbcFirebirdSqlUtil
    OracleSqlUtil
    PgsqlSqlUtil
    Schema
    SchemaReverse
    Sqlite3SqlUtil
    TableMapper)
qore_user_module("qlib/SqlUtil" "../../doxygen/SqlUtil-Full.svg")
set(QORE_DOC_EXTRA_MODULES_ConnectionProvider FileDataProvider HttpClientDataProvider RestClient RestClientIo)
qore_user_module("qlib/ConnectionProvider")
set(QORE_DOC_EXTRA_MODULES_CsvUtil ValueMask)
qore_user_module("qlib/CsvUtil")
qore_user_module("qlib/FixedLengthUtil")
qore_user_module("qlib/Mapper.qm")
qore_user_module("qlib/FtpPollerUtil.qm")
qore_user_module("qlib/BulkSqlUtil")
qore_user_module("qlib/Schema")
qore_user_module("qlib/TelnetClient.qm")
qore_user_module("qlib/TerminalFormat")
set(QORE_DOC_EXTRA_MODULES_DebugCmdLine DebugProgramControl)
qore_user_module("qlib/DebugCmdLine.qm")
qore_user_module("qlib/DiscordWebSocketClient.qm")
set(QORE_DOC_EXTRA_MODULES_HttpServer
    JsonRpcHandler
    RestHandler
    ServerSentEventHandler
    WebSocketHandler
    WebUtil
    YamlRpcHandler)
qore_user_module("qlib/HttpServer.qm")
set(QORE_DOC_EXTRA_MODULES_HttpServerAsyncIo DataProvider HttpServer ServerSentEventHandler)
qore_user_module("qlib/HttpServerAsyncIo")
qore_user_module("qlib/FtpClientIo")
set(QORE_DOC_EXTRA_MODULES_HttpClientIo ConnectionProvider HttpClientStreamingIo RestClientIo WebSocketClient)
qore_user_module("qlib/HttpClientIo")
qore_user_module("qlib/HttpClientStreamingIo")
qore_user_module("qlib/UrlDownloader")
qore_user_module("qlib/ImapClient")
set(QORE_DOC_EXTRA_MODULES_Pop3Client FtpClientIo)
qore_user_module("qlib/Pop3Client.qm")
set(QORE_DOC_EXTRA_MODULES_RestSchemaValidator RestClient RestHandler)
qore_user_module("qlib/RestSchemaValidator.qm")
qore_user_module("qlib/SewioWebSocketClient.qm")
qore_user_module("qlib/SmtpClient.qm")
set(QORE_DOC_EXTRA_MODULES_WebSocketHandler HttpServer)
qore_user_module("qlib/WebSocketHandler.qm")
set(QORE_DOC_EXTRA_MODULES_WebUtil HttpServer)
qore_user_module("qlib/WebUtil.qm")

# base 5 modules
qore_user_module("qlib/ProviderIndex")
qore_user_module("qlib/ServerSentEventClient")
qore_user_module("qlib/MssqlSqlUtilBase.qm")
qore_user_module("qlib/MysqlSqlUtil.qm")
set(QORE_DOC_EXTRA_MODULES_OracleSqlUtilBase OracleSqlUtil)
qore_user_module("qlib/OracleSqlUtilBase.qm")
set(QORE_DOC_EXTRA_MODULES_PgsqlSqlUtilBase SchemaReverse)
qore_user_module("qlib/PgsqlSqlUtilBase.qm")
qore_user_module("qlib/Sqlite3SqlUtil.qm")
qore_user_module("qlib/XdbcFirebirdSqlUtilBase.qm")
set(QORE_DOC_EXTRA_MODULES_WebSocketClient HttpServer RestClientIo)
qore_user_module("qlib/WebSocketClient.qm")
qore_user_module("qlib/TableMapper.qm")
qore_user_module("qlib/DbDataProvider")
qore_user_module("qlib/FtpPoller.qm")
qore_user_module("qlib/SchemaReverse.qm")
set(QORE_DOC_EXTRA_MODULES_DebugHandler HttpServer)
qore_user_module("qlib/DebugHandler.qm")
qore_user_module("qlib/DebugLinenoiseCmdLine.qm")
qore_user_module("qlib/AsyncApi.qm" "../doxygen/asyncapi-logo.svg")
set(QORE_DOC_EXTRA_MODULES_OpenApi3 RestClientIo RestHandler)
qore_user_module("qlib/OpenApi3.qm" "../doxygen/openapi-logo.svg")
set(QORE_DOC_EXTRA_MODULES_RestHandler DataStreamRequestHandler HttpServer json)
qore_user_module("qlib/RestHandler.qm")
set(QORE_DOC_EXTRA_MODULES_Swagger RestClientIo RestHandler)
qore_user_module("qlib/Swagger.qm")
qore_user_module("qlib/VscDebugAdapter.qm")
qore_user_module("qlib/ImapClientDataProvider" "imap-logo-white.svg")
qore_user_module("qlib/Pop3ClientDataProvider" "pop3-logo-white.svg")

# base 6 modules
qore_user_module("qlib/FreetdsSqlUtil.qm")
qore_user_module("qlib/JdbcMicrosoftSqlUtil.qm")
qore_user_module("qlib/OracleSqlUtil.qm")
qore_user_module("qlib/JdbcOracleSqlUtil.qm")
qore_user_module("qlib/PgsqlSqlUtil.qm")
qore_user_module("qlib/JdbcPostgresqlSqlUtil.qm")
qore_user_module("qlib/JdbcFirebirdSqlUtil.qm")
qore_user_module("qlib/OdbcFirebirdSqlUtil.qm")
set(QORE_DOC_EXTRA_MODULES_RestClient AwsRestClient MewsRestClient RestClientIo SalesforceRestClient)
qore_user_module("qlib/RestClient.qm")
set(QORE_DOC_EXTRA_MODULES_RestClientIo AssemblyAiRestClient AwsRestClient DataStreamClientIo SalesforceRestClient)
qore_user_module("qlib/RestClientIo.qm")


# base 7 modules
qore_user_module("qlib/SalesforceRestClient.qm")
qore_user_module("qlib/SewioRestClient.qm")
qore_user_module("qlib/ZeyosRestClient.qm")
qore_user_module("qlib/BigCommerceRestClient.qm")
qore_user_module("qlib/BillwerkRestClient.qm")
qore_user_module("qlib/BitlyRestClient.qm")
qore_user_module("qlib/CircleRestClient.qm")
qore_user_module("qlib/InsightlyRestClient.qm")
qore_user_module("qlib/SmartSheetRestClient.qm")
qore_user_module("qlib/GorgiasRestClient.qm")
qore_user_module("qlib/Sap4HanaRestClient.qm")
qore_user_module("qlib/CdsRestClient.qm")
qore_user_module("qlib/ChargebeeRestClient.qm")
qore_user_module("qlib/CloseRestClient.qm")
qore_user_module("qlib/DiscordRestClient.qm")
qore_user_module("qlib/EasyPostRestClient.qm")
qore_user_module("qlib/ElevenLabsRestClient.qm")
qore_user_module("qlib/FirecrawlRestClient.qm")
qore_user_module("qlib/FreshBooksRestClient.qm")
qore_user_module("qlib/FreshsalesRestClient.qm")
qore_user_module("qlib/GeminiRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_GraphQL DataProvider GraphQLHandler)
qore_user_module("qlib/GraphQL")
qore_user_module("qlib/GraphQLClient.qm" "../doxygen/graphql-logo.svg")
set(QORE_DOC_EXTRA_MODULES_GraphQLDataProvider GraphQLHandler)
qore_user_module("qlib/GraphQLDataProvider")
set(QORE_DOC_EXTRA_MODULES_GraphQLHandler HttpServer GraphQLDataProvider)
qore_user_module("qlib/GraphQLHandler")
qore_user_module("qlib/LinearRestClient.qm")
qore_user_module("qlib/LinkedInRestClient.qm")
qore_user_module("qlib/PaddleRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_StripeRestClient StripeDataProvider)
qore_user_module("qlib/StripeRestClient.qm")
qore_user_module("qlib/WaveRestClient.qm")
qore_user_module("qlib/WooCommerceRestClient.qm")
qore_user_module("qlib/GoogleRestClient.qm")
qore_user_module("qlib/HueRestClient.qm")
qore_user_module("qlib/JotformRestClient.qm")
qore_user_module("qlib/MailgunRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_MewsRestClient AwsRestClient)
qore_user_module("qlib/MewsRestClient.qm")
qore_user_module("qlib/NetSuiteRestClient.qm")
qore_user_module("qlib/AftershipRestClient.qm")
qore_user_module("qlib/BaseLinkerRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_AnthropicRestClient QoreLlmUtils)
qore_user_module("qlib/AnthropicRestClient.qm")
qore_user_module("qlib/VoyageRestClient.qm")
qore_user_module("qlib/SGLangRestClient.qm")
qore_user_module("qlib/BgeM3RestClient.qm")
qore_user_module("qlib/TallyRestClient.qm")
qore_user_module("qlib/OneDriveRestClient.qm")
qore_user_module("qlib/DropboxRestClient.qm")
qore_user_module("qlib/GrokRestClient.qm")
qore_user_module("qlib/HuggingFaceRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_OpenAiRestClient GrokRestClient PerplexityRestClient SGLangRestClient)
qore_user_module("qlib/OpenAiRestClient.qm")
qore_user_module("qlib/PerplexityRestClient.qm")
qore_user_module("qlib/SegmentRestClient.qm")
qore_user_module("qlib/ServiceNowRestClient.qm")
qore_user_module("qlib/LemlistRestClient.qm")
qore_user_module("qlib/ShipStationRestClient.qm")
qore_user_module("qlib/SendCloudRestClient.qm")
qore_user_module("qlib/SystemeIoRestClient.qm")
qore_user_module("qlib/CustomerIoRestClient.qm")
qore_user_module("qlib/InstantlyRestClient.qm")
qore_user_module("qlib/ShippoRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_DeelRestClient DeelDataProvider)
qore_user_module("qlib/DeelRestClient.qm")
qore_user_module("qlib/GoHighLevelRestClient.qm")
qore_user_module("qlib/PdfCoRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_ConvertApiRestClient ConvertApiDataProvider)
qore_user_module("qlib/ConvertApiRestClient.qm")
qore_user_module("qlib/ApolloRestClient.qm")
qore_user_module("qlib/KeapRestClient.qm")
qore_user_module("qlib/KitRestClient.qm")
qore_user_module("qlib/ConstantContactRestClient.qm")
qore_user_module("qlib/SquareRestClient.qm")
qore_user_module("qlib/SquarespaceRestClient.qm")
qore_user_module("qlib/TableauRestClient.qm")
qore_user_module("qlib/Cin7CoreRestClient.qm")
qore_user_module("qlib/ClickFunnelsRestClient.qm")
qore_user_module("qlib/UnbounceRestClient.qm")
qore_user_module("qlib/UnleashedRestClient.qm")
qore_user_module("qlib/KatanaRestClient.qm")
qore_user_module("qlib/ZohoBooksRestClient.qm")
qore_user_module("qlib/ZohoInventoryRestClient.qm")
qore_user_module("qlib/ZohoInvoiceRestClient.qm")
qore_user_module("qlib/AwsRestClient.qm")
qore_user_module("qlib/AwsEventStream.qm")
qore_user_module("qlib/AzureAuth.qm")
set(QORE_DOC_EXTRA_MODULES_AzureOpenAiRestClient AzureOpenAiDataProvider QoreLlmUtils)
qore_user_module("qlib/AzureOpenAiRestClient.qm")
qore_user_module("qlib/AzureOpenAiDataProvider" "azure-logo.svg;azure-openai-v1.json;azure-openai-audio.json")
set(QORE_DOC_EXTRA_MODULES_BedrockRestClient QoreLlmUtils QoreRagUtils)
qore_user_module("qlib/BedrockRestClient.qm")
qore_user_module("qlib/BedrockDataProvider" "bedrock-logo.svg;bedrock-control-openapi.json;bedrock-runtime-openapi.json")
set(QORE_DOC_EXTRA_MODULES_VertexAiRestClient QoreLlmUtils QoreRagUtils)
qore_user_module("qlib/VertexAiRestClient.qm")
qore_user_module("qlib/VertexAiDataProvider" "vertex-ai-logo.svg")
qore_user_module("qlib/DeepSeekRestClient.qm")
qore_user_module("qlib/DeepSeekDataProvider" "deepseek-logo.svg")
qore_user_module("qlib/DeepgramRestClient.qm")
qore_user_module("qlib/DeepgramDataProvider" "deepgram-logo.svg")
qore_user_module("qlib/AssemblyAiRestClient.qm")
qore_user_module("qlib/AssemblyAiDataProvider" "assemblyai-logo.svg;assemblyai-transcripts-openapi.json;assemblyai-llm-gateway-openapi.json;assemblyai-streaming-token-openapi.json;assemblyai-voice-agent-token-openapi.json;assemblyai-agents-openapi.json;assemblyai-webhooks-openapi.json;assemblyai-sync-api-openapi.json;assemblyai-dictation-openapi.json;assemblyai-import.json")
qore_user_module("qlib/AwsTextractRestClient.qm")
qore_user_module("qlib/AwsTextractDataProvider" "aws-textract-logo.svg;textract-types.json;textract-service-2.json;botocore-LICENSE.txt;textract-model-NOTICE.txt")
# Legal notices are not among the shared module-resource glob extensions.
install(FILES qlib/AwsTextractDataProvider/botocore-LICENSE.txt
    qlib/AwsTextractDataProvider/textract-model-NOTICE.txt
    DESTINATION ${QORE_USER_MODULES_DIR}/AwsTextractDataProvider COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
if(QORE_BUILD_AOT_MODULES)
    install(FILES qlib/AwsTextractDataProvider/botocore-LICENSE.txt
        qlib/AwsTextractDataProvider/textract-model-NOTICE.txt
        DESTINATION ${QORE_AOT_MODULES_DIR}/AwsTextractDataProvider COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
endif()
qore_user_module("qlib/GoogleDocumentAiRestClient.qm")
qore_user_module("qlib/GoogleCloudStorageRestClient.qm")
qore_user_module("qlib/GoogleDocumentAiDataProvider" "google-document-ai-logo.svg"
    "google-document-ai-discovery-v1.json" "google-document-ai-discovery-v1beta3.json"
    "google-document-ai-openapi-v1.json" "google-document-ai-openapi-v1beta3.json"
    "google-document-ai-manifest.json" "google-document-ai-inventory.json"
    "google-discovery-LICENSE" "google-discovery-NOTICE")
install(FILES qlib/GoogleDocumentAiDataProvider/google-discovery-LICENSE
    qlib/GoogleDocumentAiDataProvider/google-discovery-NOTICE
    DESTINATION ${QORE_USER_MODULES_DIR}/GoogleDocumentAiDataProvider COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
if (QORE_BUILD_AOT_MODULES)
    install(FILES qlib/GoogleDocumentAiDataProvider/google-discovery-LICENSE
        qlib/GoogleDocumentAiDataProvider/google-discovery-NOTICE
        DESTINATION ${QORE_AOT_MODULES_DIR}/GoogleDocumentAiDataProvider COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
endif()
qore_user_module("qlib/AzureDocumentIntelligenceRestClient.qm")
qore_user_module("qlib/AzureDocumentIntelligenceDataProvider"
    "azure-document-intelligence-logo.svg;azure-document-intelligence-openapi.json;azure-document-intelligence-streams.json;azure-document-intelligence-inventory.json;azure-document-intelligence-swagger.json;microsoft-LICENSE.txt;microsoft-NOTICE.txt")
install(FILES qlib/AzureDocumentIntelligenceDataProvider/microsoft-LICENSE.txt
    qlib/AzureDocumentIntelligenceDataProvider/microsoft-NOTICE.txt
    DESTINATION ${QORE_USER_MODULES_DIR}/AzureDocumentIntelligenceDataProvider COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
if(QORE_BUILD_AOT_MODULES)
    install(FILES qlib/AzureDocumentIntelligenceDataProvider/microsoft-LICENSE.txt
        qlib/AzureDocumentIntelligenceDataProvider/microsoft-NOTICE.txt
        DESTINATION ${QORE_AOT_MODULES_DIR}/AzureDocumentIntelligenceDataProvider COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
endif()
qore_user_module("qlib/StabilityAiRestClient" "stability-openapi.json;stability-provenance.json;stability-presentation.json")
qore_user_module("qlib/StabilityAiDataProvider" "stability-ai-logo.svg")
qore_user_module("qlib/BflRestClient" "bfl-openapi.json;bfl-provenance.json;bfl-vendor-main.json;bfl-vendor-licenses.json;bfl-vendor-video-edit.json;bfl-vendor-lora.txt;bfl-vendor-comfy.txt;bfl-vendor-comfy-license.txt")
# Preserve companion contract sources and their legal notice beside both installed representations.
install(FILES qlib/BflRestClient/bfl-vendor-lora.txt qlib/BflRestClient/bfl-vendor-comfy.txt
    qlib/BflRestClient/bfl-vendor-comfy-license.txt
    DESTINATION ${QORE_USER_MODULES_DIR}/BflRestClient COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
if(QORE_BUILD_AOT_MODULES)
    install(FILES qlib/BflRestClient/bfl-vendor-lora.txt qlib/BflRestClient/bfl-vendor-comfy.txt
        qlib/BflRestClient/bfl-vendor-comfy-license.txt
        DESTINATION ${QORE_AOT_MODULES_DIR}/BflRestClient COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
endif()
qore_user_module("qlib/BflDataProvider" "bfl-logo.svg")
set(QORE_DOC_EXTRA_MODULES_GroqRestClient GrokRestClient QoreLlmUtils)
qore_user_module("qlib/GroqRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_GroqDataProvider GrokDataProvider)
qore_user_module("qlib/GroqDataProvider" "groq-logo.svg")
set(QORE_DOC_EXTRA_MODULES_TogetherRestClient QoreLlmUtils QoreRagUtils)
qore_user_module("qlib/TogetherRestClient.qm")
qore_user_module("qlib/TogetherDataProvider" "together-ai-logo.svg"
    "together-v1-openapi.json" "together-v2-openapi.json")
set(QORE_DOC_EXTRA_MODULES_FireworksRestClient QoreLlmUtils QoreRagUtils)
qore_user_module("qlib/FireworksRestClient.qm")
qore_user_module("qlib/FireworksDataProvider" "fireworks-ai-logo.svg;fireworks-control-openapi.yaml;fireworks-upload-openapi.yaml;fireworks-text-openapi.yaml;fireworks-responses-openapi.yaml;fireworks-messages-openapi.yaml")
set(QORE_DOC_EXTRA_MODULES_OllamaRestClient OllamaDataProvider)
qore_user_module("qlib/OllamaRestClient.qm")
qore_user_module("qlib/OllamaDataProvider" "ollama-logo.svg")
set(QORE_DOC_EXTRA_MODULES_JinaRestClient JinaDataProvider)
qore_user_module("qlib/JinaRestClient.qm")
qore_user_module("qlib/JinaDataProvider" "jina-logo.svg;jina-openapi.json")
set(QORE_DOC_EXTRA_MODULES_CohereRestClient QoreRagUtils)
qore_user_module("qlib/CohereRestClient.qm")
qore_user_module("qlib/CohereDataProvider" "cohere-logo.svg;cohere-openapi.yaml")
set(QORE_DOC_EXTRA_MODULES_MistralRestClient MistralDataProvider)
qore_user_module("qlib/MistralRestClient.qm")
qore_user_module("qlib/MistralDataProvider" "mistral-ai-logo.svg;mistral-openapi.json")
set(QORE_DOC_EXTRA_MODULES_ChromaRestClient QoreRagUtils)
qore_user_module("qlib/ChromaRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_ChromaDataProvider QoreRagUtils)
qore_user_module("qlib/ChromaDataProvider" "chroma-logo.svg")
set(QORE_DOC_EXTRA_MODULES_PineconeRestClient PineconeDataProvider RestSchemaActions QoreRagUtils)
qore_user_module("qlib/PineconeRestClient.qm")
qore_user_module("qlib/PineconeDataProvider" "pinecone-logo.svg;pinecone-db-control.yaml;pinecone-db-data.yaml;pinecone-inference.yaml;pinecone-admin.yaml")
set(QORE_DOC_EXTRA_MODULES_WeaviateRestClient QoreRagUtils)
qore_user_module("qlib/WeaviateRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_WeaviateDataProvider QoreRagUtils)
qore_user_module("qlib/WeaviateDataProvider" "weaviate-logo.svg")
set(QORE_DOC_EXTRA_MODULES_MilvusRestClient QoreRagUtils)
qore_user_module("qlib/MilvusRestClient.qm")
set(QORE_DOC_EXTRA_MODULES_MilvusDataProvider QoreRagUtils)
qore_user_module("qlib/MilvusDataProvider" "milvus-logo.svg")
set(QORE_DOC_EXTRA_MODULES_TavilyRestClient TavilyDataProvider QoreAgentStrategies)
qore_user_module("qlib/TavilyRestClient.qm")
qore_user_module("qlib/TavilyDataProvider" "tavily-logo.svg")
set(QORE_DOC_EXTRA_MODULES_ExaRestClient ExaDataProvider QoreAgentStrategies)
qore_user_module("qlib/ExaRestClient.qm")
qore_user_module("qlib/ExaDataProvider" "exa-logo.svg;exa-openapi.json")
set(QORE_DOC_EXTRA_MODULES_LlamaParseRestClient LlamaParseDataProvider QoreRagUtils)
qore_user_module("qlib/LlamaParseRestClient.qm")
qore_user_module("qlib/LlamaParseDataProvider" "llamaparse-logo.svg;llamaparse-openapi.json")
qore_user_module("qlib/UnstructuredRestClient.qm")
qore_user_module("qlib/UnstructuredDataProvider" "unstructured-logo.svg;unstructured-platform-openapi.json")
qore_user_module("qlib/GcpAuth.qm")
set(QORE_DOC_EXTRA_MODULES_GeminiBodyShape GeminiRestClient)
qore_user_module("qlib/GeminiBodyShape.qm")
qore_user_module("qlib/SwaggerDataProvider")
qore_user_module("qlib/OpenApi3DataProvider")
qore_user_module("qlib/AsyncApiDataProvider")
qore_user_module("qlib/RestSchemaDataProvider")
qore_user_module("qlib/RestSchemaActions")
qore_user_module("qlib/BigCommerceDataProvider" "bigcommerce-logo.svg")
qore_user_module("qlib/BitlyDataProvider" "bitly-logo.svg")
qore_user_module("qlib/CircleDataProvider" "circle-logo.svg")
qore_user_module("qlib/InsightlyDataProvider" "insightly-logo.svg")
qore_user_module("qlib/SmartSheetDataProvider" "smartsheet-logo.svg")
qore_user_module("qlib/GorgiasDataProvider" "gorgias-logo.svg")
qore_user_module("qlib/CdsRestDataProvider" "dynamics-logo.svg;business-central-logo.svg")
qore_user_module("qlib/ServiceNowRestDataProvider" "servicenow-logo-white.svg;servicenow-logo-black.svg")
qore_user_module("qlib/RestClientDataProvider" "webhook-logo.svg")
qore_user_module("qlib/SearchIndexDataProvider")
qore_user_module("qlib/ElasticSearchDataProvider" "elastic-logo.svg")
qore_user_module("qlib/OpenSearchDataProvider" "opensearch-logo.svg")
set(QORE_DOC_EXTRA_MODULES_QdrantDataProvider QoreRagUtils)
qore_user_module("qlib/QdrantDataProvider" "qdrant-logo.svg")
qore_user_module("qlib/EmpathicBuildingDataProvider" "Haltian-EmpathicBuilding.svg")
qore_user_module("qlib/GeneratorDataProvider" "generator-logo.svg")
qore_user_module("qlib/MemcachedDataProvider" "memcached-logo.svg")
# MongoDbDataProvider requires the mongodb module, which is built only when libmongoc is found: without it, the
# user module could not be compiled, documented or loaded, so it is neither built nor installed.  The module's own
# CMakeLists.txt can still leave it out when the driver's packages are incomplete, so the target decides
if (TARGET mongodb)
    # The Atlas adapter documents RagPipeline while only QoreRagTypes is required at runtime.
    set(QORE_DOC_EXTRA_MODULES_MongoDbDataProvider QoreRagUtils)
    qore_user_module("qlib/MongoDbDataProvider" "mongodb-logo.svg")
else()
    message(STATUS "mongodb module not built - MongoDbDataProvider module will not be built")
endif()
qore_user_module("qlib/RedisDataProvider" "redis-logo.svg")

# base 8 modules
qore_user_module("qlib/ElasticSearchLoggerAppender.qm")
qore_user_module("qlib/OpenSearchLoggerAppender" "opensearch-logo.svg")
qore_user_module("qlib/SalesforceRestDataProvider" "salesforce-logo.svg")
qore_user_module("qlib/AwsRestClientDataProvider")
qore_user_module("qlib/AwsS3DataProvider" "amazon-s3-logo.svg")
set(QORE_DOC_EXTRA_MODULES_GoogleDataProvider GoogleCalendarDataProvider)
qore_user_module("qlib/GoogleDataProvider" "calendar.v3.json" "gmail.v1.json"
    "google-discovery-LICENSE" "google-discovery-NOTICE")
qore_user_module("qlib/DiscordDataProvider" "discord-logo.svg")
qore_user_module("qlib/EasyPostDataProvider" "easypost-logo.svg")
qore_user_module("qlib/ElevenLabsDataProvider" "elevenlabs-logo.svg")
qore_user_module("qlib/FirecrawlDataProvider" "firecrawl-logo.svg")
qore_user_module("qlib/FreshBooksDataProvider" "freshbooks-logo.svg")
qore_user_module("qlib/FreshsalesDataProvider" "freshsales-logo.svg")
qore_user_module("qlib/GeminiDataProvider" "gemini-logo.svg")
qore_user_module("qlib/LinearDataProvider" "linear-logo.svg")
qore_user_module("qlib/LinkedInDataProvider" "linkedin-logo.svg")
qore_user_module("qlib/ConfluenceRestClient.qm")
qore_user_module("qlib/ConfluenceDataProvider" "confluence-logo.svg" "confluence-openapi.json")
qore_user_module("qlib/BitbucketRestClient.qm")
qore_user_module("qlib/BitbucketDataProvider" "bitbucket-logo.svg" "bitbucket-openapi.json")
qore_user_module("qlib/GitLabRestClient.qm")
qore_user_module("qlib/GitLabDataProvider" "gitlab-logo.svg" "gitlab-openapi.yaml")
set(QORE_DOC_EXTRA_MODULES_GitHubRestClient GitHubDataProvider)
qore_user_module("qlib/GitHubRestClient.qm")
qore_user_module("qlib/GitHubDataProvider" "github-logo.svg" "github-openapi.json")
qore_user_module("qlib/XeroRestClient.qm")
qore_user_module("qlib/XeroDataProvider" "xero-logo.svg" "xero-accounting.yaml" "xero-projects.yaml")
qore_user_module("qlib/PaddleDataProvider" "paddle-logo.svg" "paddle-openapi.yaml")
qore_user_module("qlib/StripeDataProvider" "stripe-logo.svg" "stripe-openapi3.json")
set(QORE_DOC_EXTRA_MODULES_IntercomRestClient IntercomDataProvider)
qore_user_module("qlib/IntercomRestClient.qm")
qore_user_module("qlib/IntercomDataProvider" "intercom-logo.svg" "intercom-openapi.yaml")
set(QORE_DOC_EXTRA_MODULES_KlaviyoRestClient KlaviyoDataProvider)
qore_user_module("qlib/KlaviyoRestClient.qm")
qore_user_module("qlib/KlaviyoDataProvider" "klaviyo-logo.svg" "klaviyo-openapi.json")
qore_user_module("qlib/LinkedInOrganizationsDataProvider" "linkedin-logo.svg")
qore_user_module("qlib/WaveDataProvider" "wave-logo.svg")
qore_user_module("qlib/WooCommerceDataProvider" "woocommerce-logo.svg")
qore_user_module("qlib/JotformDataProvider" "jotform-logo.svg")
qore_user_module("qlib/MailgunDataProvider" "mailgun-logo.svg")
qore_user_module("qlib/MewsRestDataProvider" "../../doxygen/mews-logo-white.svg")
qore_user_module("qlib/AftershipDataProvider" "aftership-logo.svg")
qore_user_module("qlib/BaseLinkerDataProvider" "baselinker-logo.svg")
qore_user_module("qlib/AnthropicDataProvider" "anthropic-logo.svg")
qore_user_module("qlib/VoyageDataProvider" "voyage-logo.svg")
qore_user_module("qlib/SGLangDataProvider" "sglang-logo.svg")
qore_user_module("qlib/BgeM3FastApiDataProvider" "bge-m3-logo.svg")
qore_user_module("qlib/TallyDataProvider" "tally-logo.svg")
qore_user_module("qlib/OneDriveDataProvider" "onedrive-logo.svg")
qore_user_module("qlib/SharePointDataProvider" "sharepoint-logo.svg")
qore_user_module("qlib/GoogleCloudStorageDataProvider" "google-cloud-storage-logo.svg")
qore_user_module("qlib/GrokDataProvider" "grok-logo.svg")
qore_user_module("qlib/HuggingFaceDataProvider" "huggingface-logo.svg")
qore_user_module("qlib/OpenAiDataProvider" "openai-logo.svg")
qore_user_module("qlib/PerplexityDataProvider" "perplexity-logo.svg")
qore_user_module("qlib/SegmentDataProvider" "segment-logo.svg")

# base 9 modules
qore_user_module("qlib/GoogleCalendarDataProvider" "google-calendar-logo.svg")
qore_user_module("qlib/GoogleDriveDataProvider" "google-drive-logo.svg")
qore_user_module("qlib/DropboxDataProvider" "dropbox-logo.svg")
qore_user_module("qlib/GmailDataProvider" "gmail-logo.svg")
qore_user_module("qlib/ZohoBooksDataProvider" "zohobooks-logo.svg")
qore_user_module("qlib/ZohoInventoryDataProvider" "zohoinventory-logo.svg")
qore_user_module("qlib/ZohoInvoiceDataProvider" "zohoinvoice-logo.svg")
qore_user_module("qlib/LemlistDataProvider" "lemlist-logo.svg")
qore_user_module("qlib/ShipStationDataProvider" "shipstation-logo.svg")
qore_user_module("qlib/SendCloudDataProvider" "sendcloud-logo.svg")
qore_user_module("qlib/SystemeIoDataProvider" "systemeio-logo.svg")
qore_user_module("qlib/CustomerIoDataProvider" "customerio-logo.svg")
qore_user_module("qlib/InstantlyDataProvider" "instantly-logo.svg")
qore_user_module("qlib/ShippoDataProvider" "shippo-logo.svg")
qore_user_module("qlib/DeelDataProvider" "deel-logo.svg")
qore_user_module("qlib/GoHighLevelDataProvider" "gohighlevel-logo.svg")
qore_user_module("qlib/PdfCoDataProvider" "pdfco-logo.svg")
qore_user_module("qlib/ConvertApiDataProvider" "convertapi-logo.svg")
qore_user_module("qlib/ApolloDataProvider" "apollo-logo.svg")
qore_user_module("qlib/KeapDataProvider" "keap-logo.svg")
qore_user_module("qlib/KitDataProvider" "kit-logo.svg")
qore_user_module("qlib/ConstantContactDataProvider" "constantcontact-logo.svg")
qore_user_module("qlib/SquareDataProvider" "square-logo.svg")
qore_user_module("qlib/ChargebeeDataProvider" "chargebee-logo.svg")
qore_user_module("qlib/CloseDataProvider" "close-logo.svg")
qore_user_module("qlib/SquarespaceDataProvider" "squarespace-logo.svg")
qore_user_module("qlib/TableauDataProvider" "tableau-logo.svg")
qore_user_module("qlib/Cin7CoreDataProvider" "cin7core-logo.svg")
qore_user_module("qlib/ClickFunnelsDataProvider" "clickfunnels-logo.svg")
qore_user_module("qlib/UnbounceDataProvider" "unbounce-logo.svg")
qore_user_module("qlib/UnleashedDataProvider" "unleashed-logo.svg")
qore_user_module("qlib/KatanaDataProvider" "katana-logo.svg")

# modules migrated from module-json (issue #5366); build order is derived from each module's
# own %requires directives by qore_finalize_user_module_dependencies() below
qore_user_module("qlib/A2aClient")
qore_user_module("qlib/A2aClientDataProvider" "a2a-logo.svg")
qore_user_module("qlib/A2aServerHandler")
qore_user_module("qlib/FhirRestClient")
qore_user_module("qlib/FhirRestDataProvider" "fhir-logo.svg")
qore_user_module("qlib/JsonFileDataProvider" "json-file-logo.svg")
set(QORE_DOC_EXTRA_MODULES_AgUi A2aServerHandler)
qore_user_module("qlib/AgUi")
qore_user_module("qlib/JsonLd")
set(QORE_DOC_EXTRA_MODULES_JsonPatch AgUi)
qore_user_module("qlib/JsonPatch.qm")
qore_user_module("qlib/JsonRpcClientIo")
set(QORE_DOC_EXTRA_MODULES_JsonRpcConnection json)
qore_user_module("qlib/JsonRpcConnection.qm")
qore_user_module("qlib/JsonRpcHandler.qm")
qore_user_module("qlib/McpClient")
qore_user_module("qlib/McpClientDataProvider")
qore_user_module("qlib/McpServerHandler")
set(QORE_DOC_EXTRA_MODULES_DebugMcpServer DebugCmdLine DebugProgramControl McpServerHandler HttpServer)
qore_user_module("qlib/DebugMcpServer")
qore_user_module("qlib/NdjsonDataProvider")
qore_user_module("qlib/OneRecordClient")
qore_user_module("qlib/OneRecordServerHandler")

# Modules migrated from module-yaml; dependencies are derived from %requires.
if (PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR)
    set(QORE_DOC_EXTRA_MODULES_Connect HttpServer)
    qore_user_module("qlib/Connect")
    qore_user_module("qlib/ConnectDataProvider" "connect-logo.svg")
endif()
qore_user_module("qlib/DataStreamClient.qm")
set(QORE_DOC_EXTRA_MODULES_DataStreamClientIo DataStreamClient)
qore_user_module("qlib/DataStreamClientIo.qm")
set(QORE_DOC_EXTRA_MODULES_DataStreamRequestHandler HttpServer)
qore_user_module("qlib/DataStreamRequestHandler.qm")
set(QORE_DOC_EXTRA_MODULES_DataStreamUtil Connect DataStreamClient DataStreamRequestHandler)
qore_user_module("qlib/DataStreamUtil.qm")
qore_user_module("qlib/YamlDocumentDataProvider" "yaml-document-logo.svg")
set(QORE_DOC_EXTRA_MODULES_YamlRpcClient yaml)
qore_user_module("qlib/YamlRpcClient.qm")
qore_user_module("qlib/YamlRpcClientIo")
set(QORE_DOC_EXTRA_MODULES_YamlRpcHandler YamlRpcClient)
qore_user_module("qlib/YamlRpcHandler.qm")
qore_user_module("qlib/YamlSchema.qm" "../doxygen/jsonschema-logo.svg")
qore_user_module("qlib/YamlTagHandler.qm")

qore_finalize_user_module_dependencies()

# Reconcile the installed i18n catalog root against the fragments this source
# generation owns.  This must come after every call that installs catalogs: those
# calls record the fragment set, and install() rules run in declaration order,
# which is what publishes the manifest after the fragments it describes.
qore_finalize_catalog_install()

get_property(QORE_QM_METADATA_TARGETS GLOBAL PROPERTY QORE_QM_METADATA_TARGETS)
# The metadata extractor loads QoreApiMetadata from the source qlib, which holds a link to the module's AOT qmod once
# it is built.  The qmod is compiled again when one of its sources changes, including the binary modules it requires
# (astparser, reflection, json, yaml): a metadata step that ran meanwhile found the qmod out of date and loaded the
# source module instead, with a warning.  The steps therefore wait for the qmod, which also lets them run its compiled
# code; the qmod is not installed with the bootstrap component.
if (TARGET QoreApiMetadata-qmod)
    foreach(_qore_qm_metadata_target ${QORE_QM_METADATA_TARGETS})
        add_dependencies(${_qore_qm_metadata_target} QoreApiMetadata-qmod)
    endforeach()
endif()
add_custom_target(qore-bootstrap
    DEPENDS
        qore
        qcc
        qpp
        libqore
        ${QORE_AOT_BINARY_MODULE_TARGETS}
        ${QORE_QM_METADATA_TARGETS})
add_custom_target(install-qore-bootstrap
    COMMAND ${CMAKE_COMMAND}
        --install ${CMAKE_BINARY_DIR}
        --component ${QORE_INSTALL_COMPONENT_BOOTSTRAP}
    DEPENDS qore-bootstrap
    COMMENT "Installing Qore bootstrap component without qlib AOT qmods"
    USES_TERMINAL
    VERBATIM)

add_custom_target(qore-qlib-aot)
if (QORE_BUILD_AOT_MODULES)
    # every target that builds a file that the component installs: each module's .qmod and its optional-module
    # variants, as QORE_USER_MODULE_AOT_RULES() registers them (qore#8499); read here, so this must follow every
    # qore_user_module() and qore_external_user_module() call
    get_property(_qore_qlib_aot_targets GLOBAL PROPERTY QORE_QMOD_INSTALL_COMPONENT_TARGETS)
    if (_qore_qlib_aot_targets)
        add_dependencies(qore-qlib-aot ${_qore_qlib_aot_targets})
    endif()
endif()
add_custom_target(install-qore-qlib-aot
    COMMAND ${CMAKE_COMMAND}
        --install ${CMAKE_BINARY_DIR}
        --component ${QORE_INSTALL_COMPONENT_QLIB_AOT}
    DEPENDS qore-qlib-aot
    COMMENT "Installing Qore qlib AOT qmods"
    USES_TERMINAL
    VERBATIM)

# Self-healing guarantee for the in-tree source qmod symlinks.  The per-qmod
# create_symlink command only recreates a symlink when its qmod target rebuilds,
# but the qcc-format-change cleanup (RemoveSourceQmodSymlinks.cmake) removes every
# symlink into this build tree — so a partial build, or up-to-date qmods, after a
# format-changing change can leave a module without its symlink and silently fall
# back to slow source parsing at load.  This idempotent step recreates any
# missing/incorrect symlink from the already-built qmods, both on (re)configure
# and as an always-run build step after all qmod targets.
get_property(_qore_source_qmod_link_targets GLOBAL PROPERTY QORE_SOURCE_QMOD_LINK_TARGETS)
if (QORE_BUILD_AOT_MODULES AND QORE_AOT_LINK_SOURCE_MODULES
        AND _qore_source_qmod_link_targets)
    # it touches a stamp after the script, from which run_tests.sh tells whether the build has a change of the script
    # (qore#7902)
    add_custom_target(qore-ensure-source-qmod-symlinks ALL
        COMMAND ${CMAKE_COMMAND}
            -DQORE_SOURCE_QLIB_DIR=${CMAKE_SOURCE_DIR}/qlib
            -DQORE_BUILD_QMOD_DIR=${CMAKE_BINARY_DIR}/qlib-qmod
            -DQORE_QCC_FORMAT_STAMP=${QCC_FORMAT_STAMP}
            -P ${CMAKE_SOURCE_DIR}/cmake/EnsureSourceQmodSymlinks.cmake
        COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/CMakeFiles/qore-ensure-source-qmod-symlinks.stamp
        BYPRODUCTS ${CMAKE_BINARY_DIR}/CMakeFiles/qore-ensure-source-qmod-symlinks.stamp
        COMMENT "Ensuring in-tree source qmod symlinks"
        VERBATIM)
    add_dependencies(qore-ensure-source-qmod-symlinks ${_qore_source_qmod_link_targets})
    # Also heal on (re)configure so an existing build tree is corrected even
    # before the next build runs.
    if (IS_DIRECTORY ${CMAKE_BINARY_DIR}/qlib-qmod)
        execute_process(COMMAND ${CMAKE_COMMAND}
            -DQORE_SOURCE_QLIB_DIR=${CMAKE_SOURCE_DIR}/qlib
            -DQORE_BUILD_QMOD_DIR=${CMAKE_BINARY_DIR}/qlib-qmod
            -DQORE_QCC_FORMAT_STAMP=${QCC_FORMAT_STAMP}
            -P ${CMAKE_SOURCE_DIR}/cmake/EnsureSourceQmodSymlinks.cmake
            RESULT_VARIABLE _qore_ensure_qmod_links_result)
        if (NOT _qore_ensure_qmod_links_result EQUAL 0)
            message(FATAL_ERROR "Could not ensure in-tree source qmod symlinks")
        endif()
    endif()
endif()

# Configure lang Doxyfile final pass with module tag files after all modules are defined
    if (DOXYGEN_FOUND)
        # Build TAGFILES string from collected module names
        set(QORE_LANG_DOC_TAGFILES "")
    foreach(mod ${QORE_USER_MODULE_NAMES})
        qore_install_module_doxygen_tag("${mod}" "${CMAKE_BINARY_DIR}/${mod}.tag")
        # Tag file is generated in build root as {mod}.tag
        # Relative path to module html from lang html: ../../modules/{mod}/html
        set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/${mod}.tag=../../modules/${mod}/html\"")
    endforeach()
    foreach(mod astparser reflection logger_bin linenoise krb5 ml sshutil
            avro dataframe i18n json ocr protobuf tokenizer yaml mongodb)
        if(TARGET docs-${mod})
            qore_install_module_doxygen_tag("${mod}" "${CMAKE_BINARY_DIR}/modules/${mod}/${mod}.tag")
        endif()
    endforeach()
    # Add binary module tag files required for lang cross-references.
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/astparser/astparser.tag=../../modules/astparser/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/reflection/reflection.tag=../../modules/reflection/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/logger_bin/logger_bin.tag=../../modules/logger_bin/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/linenoise/linenoise.tag=../../modules/linenoise/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/krb5/krb5.tag=../../modules/krb5/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/ml/ml.tag=../../modules/ml/html\"")
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/sshutil/sshutil.tag=../../modules/sshutil/html\"")
    # the C++ library API documentation, so that lang-doc references to library symbols such as
    # QoreParseOptions::* and QoreString::* resolve
    set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/qore-lib.tag=../../library/html\"")
    # binary modules that are only built when their dependencies are present; a tag file that is
    # never generated would make every cross-reference to the module resolve to nothing
    foreach(mod avro dataframe i18n json ocr protobuf tokenizer yaml)
        if (TARGET docs-${mod})
            set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/${mod}/${mod}.tag=../../modules/${mod}/html\"")
        endif()
    endforeach()
    if (TARGET docs-mongodb)
        set(QORE_LANG_DOC_TAGFILES "${QORE_LANG_DOC_TAGFILES} \"${CMAKE_BINARY_DIR}/modules/mongodb/mongodb.tag=../../modules/mongodb/html\"")
    endif()
    set(QORE_LANG_DOC_PREDEFINED "QORE_LANG_FINAL" CACHE INTERNAL "Preprocessor definitions for lang docs (final pass)")
    set(QORE_LANG_DOC_SECTIONS "QORE_LANG_FINAL" CACHE INTERNAL "Enabled sections for lang docs (final pass)")
    message(STATUS "Configuring Doxyfile for lang final pass with module cross-references")
    configure_file(${CMAKE_SOURCE_DIR}/doxygen/lang/Doxyfile.in ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.final @ONLY)

    # docs-lang-final: rebuilds lang docs after all modules are built, with module tagfiles
    # This enables @ref links from lang docs to module symbols
    add_custom_target(docs-lang-final
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.final
        ${QORE_DOC_CHECK_DECLARATIONS_FINAL}
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/*.js
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.js
        COMMENT "Generating API documentation with Doxygen for: lang (final pass with module cross-references)"
        VERBATIM
    )
    add_dependencies(docs-lang-final qore)

    # docs-lang-final-fast: same as docs-lang-final but without module dependencies
    # Use this for quick testing when module docs are already built manually
    add_custom_target(docs-lang-final-fast
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/docs/lang/html
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.final
        ${QORE_DOC_CHECK_DECLARATIONS_FINAL}
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/*.js
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.html ${CMAKE_BINARY_DIR}/docs/lang/html/search/*.js
        COMMENT "Generating API documentation with Doxygen for: lang (final pass, no module deps)"
        VERBATIM
    )
    add_dependencies(docs-lang-final-fast qore ${QORE_DOC_TOOL_MODULES})
    if (TARGET check-release-notes)
        add_dependencies(docs-lang-final check-release-notes)
        add_dependencies(docs-lang-final-fast check-release-notes)
    endif()

    # docs-lang-final depends on all module docs (so their tagfiles exist)
    foreach(mod ${QORE_USER_MODULE_NAMES})
        add_dependencies(docs-lang-final docs-${mod})
    endforeach()
    # Binary module doc dependencies
    add_dependencies(docs-lang-final docs-lib docs-astparser docs-reflection docs-logger_bin docs-linenoise docs-krb5 docs-ml docs-sshutil)
    foreach(mod avro dataframe i18n json ocr protobuf tokenizer yaml)
        if (TARGET docs-${mod})
            add_dependencies(docs-lang-final docs-${mod})
        endif()
    endforeach()
    if (TARGET docs-mongodb)
        add_dependencies(docs-lang-final docs-mongodb)
    endif()

    # Tag files imported by each bundled native module's final documentation pass: the modules whose pages the
    # module's documentation links to (see qore_bundled_module_two_phase_docs()); importing every module's tag
    # file instead copies all their symbols into the module's search index (#6350).  A missing entry fails the
    # module's final pass with an error that names the module to add here (doxygen/check-module-doc-references.py,
    # #6367); do not widen the set.  A name that is not a module fails the configure.  Like
    # QORE_DOC_EXTRA_MODULES_<mod> for user modules, these are the documentation references.
    set(QORE_DOC_REFERENCE_MODULES_astparser Qdx QoreApiMetadata QoreCodeFormat)
    set(QORE_DOC_REFERENCE_MODULES_avro AvroUtil DataProvider)
    set(QORE_DOC_REFERENCE_MODULES_dataframe DataProvider DataProviderDataFrame SqlUtil ml)
    set(QORE_DOC_REFERENCE_MODULES_i18n ParseOptions Util)
    set(QORE_DOC_REFERENCE_MODULES_json A2aClient A2aClientDataProvider A2aServerHandler AgUi Connect DataProvider
        FhirRestClient FhirRestDataProvider HttpClientIo HttpServerUtil JsonFileDataProvider JsonLd JsonPatch
        JsonRpcClientIo JsonRpcConnection JsonRpcHandler McpClient McpClientDataProvider McpServerHandler
        NdjsonDataProvider OneRecordClient OneRecordServerHandler QUnit Schema dataframe)
    set(QORE_DOC_REFERENCE_MODULES_krb5 Krb5Util)
    set(QORE_DOC_REFERENCE_MODULES_linenoise DebugLinenoiseCmdLine QoreHistory)
    set(QORE_DOC_REFERENCE_MODULES_logger_bin Logger Util)
    set(QORE_DOC_REFERENCE_MODULES_ml DataProvider DataProviderML QoreMLUtils QoreModelRegistry QoreOnnxExport
        QoreOnnxTools QoreRagUtils QoreTokenizerUtils dataframe tokenizer)
    set(QORE_DOC_REFERENCE_MODULES_mongodb MongoDbDataProvider)
    set(QORE_DOC_REFERENCE_MODULES_ocr QoreOcrUtils)
    set(QORE_DOC_REFERENCE_MODULES_protobuf Connect QoreOnnxExport Schema)
    set(QORE_DOC_REFERENCE_MODULES_reflection ConnectionProvider DataProvider QoreApiMetadata)
    set(QORE_DOC_REFERENCE_MODULES_tokenizer DataProviderML QoreTokenizerUtils ml)
    set(QORE_DOC_REFERENCE_MODULES_yaml Connect ConnectDataProvider DataProvider DataStreamClient
        DataStreamClientIo DataStreamRequestHandler DataStreamUtil HttpClientIo HttpServerUtil RestClient Schema
        YamlDocumentDataProvider YamlRpcClient YamlRpcClientIo YamlRpcHandler YamlSchema YamlTagHandler)
    if (NOT PROTOBUF_COMPILER_IMPORTER_INCLUDE_DIR)
        # the user modules that are not built without the protobuf module (see above)
        foreach(mod json ml yaml)
            list(REMOVE_ITEM QORE_DOC_REFERENCE_MODULES_${mod} Connect ConnectDataProvider QoreOnnxExport)
        endforeach()
    endif()

    # Native module landing pages link back into qlib. Keep their final rendering
    # behind all initial indexes, and keep the shared language index immutable.
    qore_bundled_module_two_phase_docs(
        "astparser;reflection;logger_bin;linenoise;krb5;ml;sshutil;avro;dataframe;i18n;json;ocr;protobuf;tokenizer;yaml;mongodb"
        "${QORE_USER_MODULE_NAMES}")
    file(APPEND "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.lang.final" "\nGENERATE_TAGFILE =\n")

    # docs depends on docs-lang-final (the final lang docs with module cross-refs)
    add_dependencies(docs docs-lang-final)
endif()

include(cmake/QorePerfTargets.cmake)

# print info
message(STATUS "")
message(STATUS "Implicit link libraries and flags detected for C++: ${CMAKE_CXX_IMPLICIT_LINK_LIBRARIES}")
qore_config_info()
