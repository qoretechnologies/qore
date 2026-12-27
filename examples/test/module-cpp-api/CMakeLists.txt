# Test modules for the module C++ API mechanism (see include/qore/QoreModuleCppApi.h).
#
# "cppapitest" publishes a C++ API; "cppapiuser" consumes it from C++ and exposes the result to
# Qore-language code so that module-cpp-api.qtest can drive the mechanism.  Neither links against
# the other, and neither is installed: both are built into ${CMAKE_BINARY_DIR}/modules/<name> so
# that run_tests.sh puts them on QORE_MODULE_DIR along with the real binary modules.

include(${CMAKE_SOURCE_DIR}/cmake/QoreMacros.cmake)

set(_cppapi_test_module_suffix "-api-${MODULE_API_MAJOR}.${MODULE_API_MINOR}.qmod")

# --- the producer -------------------------------------------------------------------------------

add_library(cppapitest MODULE cppapitest-module.cpp)
add_dependencies(cppapitest libqore)
target_include_directories(cppapitest PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(cppapitest PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    # DLLLOCAL hides symbols as in every other module (see QORE_BINARY_MODULE_INTERN2 in QoreMacros.cmake)
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(cppapitest PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/cppapitest")

# --- the consumer -------------------------------------------------------------------------------

qore_wrap_qpp_value(CPPAPIUSER_QPP_SOURCES ql_cppapiuser.qpp ql_cppapiuser_callctx.qpp QC_ProgramContextProbe.qpp
    QC_SerializationIndexProbe.qpp QC_ExceptionResultProbe.qpp QC_PollableProbe.qpp QC_MemberWriteProbe.qpp
    QC_MemberAccessorProbe.qpp QC_SharedObjectProbe.qpp QC_UnlistedShapeProbe.qpp
    QC_ExtraArgsProbe.qpp QC_StreamProbe.qpp)
add_custom_target(CPPAPIUSER_QPP_GENERATED_FILES DEPENDS qpp ${CPPAPIUSER_QPP_SOURCES})

add_library(cppapiuser MODULE cppapiuser-module.cpp ${CPPAPIUSER_QPP_SOURCES})
add_dependencies(cppapiuser libqore CPPAPIUSER_QPP_GENERATED_FILES)
target_include_directories(cppapiuser PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(cppapiuser PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    # DLLLOCAL hides symbols as in every other module (see QORE_BINARY_MODULE_INTERN2 in QoreMacros.cmake)
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(cppapiuser PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/cppapiuser")

# the mechanism resolves symbols through the module's own dlopen() handle, so neither module is
# linked against the other or against libqore; macOS needs the same dynamic lookup that
# QORE_BINARY_MODULE_INTERN2 sets up for installed modules
if (CMAKE_HOST_APPLE)
    target_link_options(cppapitest PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    target_link_options(cppapiuser PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the modules with exit-time code that is not safe in a child created with fork() -------------
# (see fork-exit/forkexit-module.cpp): one source built twice, with an atexit() handler (forkexita, whose fork
# handler has a leaf rank) and with a static destructor (forkexitb, whose fork handler has the reset rank)

# --- the modules with a module command handler (issue #5699) ---------------------------------------------------
# one source built twice (module-command/cmdctx-module.cpp): cmdctxaware declares that its handler honors the
# restrictions of the code that issues a command (QoreModuleInfo::cmd_caller_aware), cmdctxlegacy does not

foreach(_cmdctx_module cmdctxaware cmdctxlegacy)
    if (_cmdctx_module STREQUAL "cmdctxaware")
        set(_cmdctx_aware true)
    else()
        set(_cmdctx_aware false)
    endif()
    add_library(${_cmdctx_module} MODULE module-command/cmdctx-module.cpp)
    add_dependencies(${_cmdctx_module} libqore)
    target_include_directories(${_cmdctx_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_cmdctx_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        CMDCTX_ID=${_cmdctx_module}
        CMDCTX_NAME="${_cmdctx_module}"
        CMDCTX_AWARE=${_cmdctx_aware}
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_cmdctx_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_cmdctx_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_cmdctx_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()

# --- the module with builtins of the uncontrolled-API functional domain (qore#5741) ----------------------------------
# a builtin class that Qore code can inherit and builtins with a default argument whose evaluation is visible
# (uncontrolled-api/uncontrolledprobe-module.cpp)

add_library(uncontrolledprobe MODULE uncontrolled-api/uncontrolledprobe-module.cpp)
add_dependencies(uncontrolledprobe libqore)
target_include_directories(uncontrolledprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(uncontrolledprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(uncontrolledprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/uncontrolledprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(uncontrolledprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that adds a method to another module's class (qore#7832) ------------------------------------------
# (uncontrolled-api/uncontrolledaddmethod-module.cpp)

add_library(uncontrolledaddmethod MODULE uncontrolled-api/uncontrolledaddmethod-module.cpp)
add_dependencies(uncontrolledaddmethod libqore)
target_include_directories(uncontrolledaddmethod PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(uncontrolledaddmethod PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(uncontrolledaddmethod PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/uncontrolledaddmethod")
if (CMAKE_HOST_APPLE)
    target_link_options(uncontrolledaddmethod PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that declares the restriction classes that its runtime enforces (qore#7832) ------------------------
# (uncontrolled-api/uncontrolledenforce-module.cpp)

add_library(uncontrolledenforce MODULE uncontrolled-api/uncontrolledenforce-module.cpp)
add_dependencies(uncontrolledenforce libqore)
target_include_directories(uncontrolledenforce PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(uncontrolledenforce PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(uncontrolledenforce PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/uncontrolledenforce")
if (CMAKE_HOST_APPLE)
    target_link_options(uncontrolledenforce PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that runs code of a Program with and without entering it (qore#6185) ---------------------------------
# (program-tlpd/tlpdprobe-module.cpp)

add_library(tlpdprobe MODULE program-tlpd/tlpdprobe-module.cpp)
add_dependencies(tlpdprobe libqore)
target_include_directories(tlpdprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(tlpdprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(tlpdprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/tlpdprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(tlpdprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module whose initialization creates an object construction expression (issue #7928) -------------------------
# (module-init-parse-sink/parsesinkprobe-module.cpp)

add_library(parsesinkprobe MODULE module-init-parse-sink/parsesinkprobe-module.cpp)
add_dependencies(parsesinkprobe libqore)
target_include_directories(parsesinkprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(parsesinkprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(parsesinkprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/parsesinkprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(parsesinkprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module with a DBI driver that reports the setters of its options (qore#5741) --------------------------------
# (datasource-option-setter/dsoptprobe-module.cpp)

add_library(dsoptprobe MODULE datasource-option-setter/dsoptprobe-module.cpp)
add_dependencies(dsoptprobe libqore)
target_include_directories(dsoptprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(dsoptprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(dsoptprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/dsoptprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(dsoptprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module with DBI drivers that report the destinations of their connections (qore#5747) ------------------------
# (datasource-sandbox-targets/dbitargetprobe-module.cpp)

add_library(dbitargetprobe MODULE datasource-sandbox-targets/dbitargetprobe-module.cpp)
add_dependencies(dbitargetprobe libqore)
target_include_directories(dbitargetprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(dbitargetprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(dbitargetprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/dbitargetprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(dbitargetprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that creates builtin classes for the calling Program (qore#7677) --------------------------------------
# (restricted-builtin-class/restrictedbuiltinprobe-module.cpp)

add_library(restrictedbuiltinprobe MODULE restricted-builtin-class/restrictedbuiltinprobe-module.cpp)
add_dependencies(restrictedbuiltinprobe libqore)
target_include_directories(restrictedbuiltinprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(restrictedbuiltinprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(restrictedbuiltinprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/restrictedbuiltinprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(restrictedbuiltinprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that reports the Program of the code at a builtin call site (qore#7028) ------------------------------
# (call-site-program/callsiteprobe-module.cpp)

add_library(callsiteprobe MODULE call-site-program/callsiteprobe-module.cpp)
add_dependencies(callsiteprobe libqore)
target_include_directories(callsiteprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(callsiteprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(callsiteprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/callsiteprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(callsiteprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

foreach(_forkexit_module forkexita forkexitb)
    add_library(${_forkexit_module} MODULE fork-exit/forkexit-module.cpp)
    add_dependencies(${_forkexit_module} libqore)
    target_include_directories(${_forkexit_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_forkexit_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        FORKEXIT_ID=${_forkexit_module}
        FORKEXIT_NAME="${_forkexit_module}"
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_forkexit_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_forkexit_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_forkexit_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
target_compile_definitions(forkexita PRIVATE FORKEXIT_NS="ForkExitA" FORKEXIT_ATEXIT=1 FORKEXIT_RANK=QFR_MODULE_LEAF)
target_compile_definitions(forkexitb PRIVATE FORKEXIT_NS="ForkExitB" FORKEXIT_ATEXIT=0 FORKEXIT_RANK=QFR_MODULE_RESET)

# --- the plugin modules whose load order changes the process-global ids of their operations ------------------
# (see plugin-order/pluginorder-module.cpp and plugin-order/plugin-order-identity.qtest): one source built twice

foreach(_pluginorder_module pluginordera pluginorderb)
    add_library(${_pluginorder_module} MODULE plugin-order/pluginorder-module.cpp)
    add_dependencies(${_pluginorder_module} libqore)
    target_include_directories(${_pluginorder_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_pluginorder_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        PLUGINORDER_ID=${_pluginorder_module}
        PLUGINORDER_NAME="${_pluginorder_module}"
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_pluginorder_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_pluginorder_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_pluginorder_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
target_compile_definitions(pluginordera PRIVATE PLUGINORDER_NS="PluginOrderA" PLUGINORDER_OFFSET=1000)
target_compile_definitions(pluginorderb PRIVATE PLUGINORDER_NS="PluginOrderB" PLUGINORDER_OFFSET=2000)

# --- the modules that declare dependencies in their module description ----------------------------
# (see module-deps/moddep-module.cpp and module-deps/module-deps-hash.qtest): one source built twice; moddepuser
# declares moddepbase as a dependency (qore#7796)

foreach(_moddep_module moddepbase moddepuser)
    add_library(${_moddep_module} MODULE module-deps/moddep-module.cpp)
    add_dependencies(${_moddep_module} libqore)
    target_include_directories(${_moddep_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_moddep_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        MODDEP_ID=${_moddep_module}
        MODDEP_NAME="${_moddep_module}"
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_moddep_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_moddep_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_moddep_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
target_compile_definitions(moddepbase PRIVATE MODDEP_NS="ModDepBase")
target_compile_definitions(moddepuser PRIVATE MODDEP_NS="ModDepUser" MODDEP_DEPENDENCY="moddepbase")

# --- the modules that declare a module API version -----------------------------------------------
# (see module-api/apiprobe-module.cpp and module-api/module-api-version.qtest): one source built twice, declaring
# the module API of the headers (apicur) and its preceding minor (apiold); the latter has the file name
# and descriptor of a module compiled with the previous headers.

foreach(_apiprobe_module apicur apiold)
    add_library(${_apiprobe_module} MODULE module-api/apiprobe-module.cpp)
    add_dependencies(${_apiprobe_module} libqore)
    target_include_directories(${_apiprobe_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_apiprobe_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        APIPROBE_ID=${_apiprobe_module}
        APIPROBE_NAME="${_apiprobe_module}"
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_apiprobe_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_apiprobe_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_apiprobe_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
math(EXPR _apiprobe_old_minor "${MODULE_API_MINOR} - 1")
set_target_properties(apiold PROPERTIES SUFFIX "-api-${MODULE_API_MAJOR}.${_apiprobe_old_minor}.qmod")
target_compile_definitions(apicur PRIVATE APIPROBE_MAJOR=QORE_MODULE_API_MAJOR APIPROBE_MINOR=QORE_MODULE_API_MINOR)
target_compile_definitions(apiold PRIVATE APIPROBE_MAJOR=${MODULE_API_MAJOR} APIPROBE_MINOR=${_apiprobe_old_minor})

# --- the module that owns Programs, which it deletes when it is deleted ---------------------------
# (see program-owner/tdpgmowner-module.cpp and program-owner/program-owner-teardown.qtest)

add_library(tdpgmowner MODULE program-owner/tdpgmowner-module.cpp)
add_dependencies(tdpgmowner libqore)
target_include_directories(tdpgmowner PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(tdpgmowner PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(tdpgmowner PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/tdpgmowner")
if (CMAKE_HOST_APPLE)
    target_link_options(tdpgmowner PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module with builtin namespaces that user modules declare into -------------------------------------
# (see builtin-ns-exports/exportprobe-module.cpp and builtin-ns-exports/builtin-ns-exports.qtest; qore#8708)

add_library(exportprobe MODULE builtin-ns-exports/exportprobe-module.cpp)
add_dependencies(exportprobe libqore)
target_include_directories(exportprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(exportprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(exportprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/exportprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(exportprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that creates builtin classes at run time while their parent classes get base classes ---------
# (see builtin-ancestry/ancestryprobe-module.cpp and builtin-ancestry/builtin-ancestry.qtest; qore#7614)

add_library(ancestryprobe MODULE builtin-ancestry/ancestryprobe-module.cpp)
add_dependencies(ancestryprobe libqore)
target_include_directories(ancestryprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(ancestryprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(ancestryprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/ancestryprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(ancestryprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module whose builtin classes are created with paths that do not name them -------------------------------
# (see aot-builtin-parent/aotparentprobe-module.cpp and aot-builtin-parent/aot-builtin-parent.qtest; qore#8648)

add_library(aotparentprobe MODULE aot-builtin-parent/aotparentprobe-module.cpp)
add_dependencies(aotparentprobe libqore)
target_include_directories(aotparentprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(aotparentprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(aotparentprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/aotparentprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(aotparentprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the modules whose namespaces are created with short paths and added to other namespaces -------
# (see aot-short-path-ns/aotspnprobe-module.cpp and aot-short-path-ns/*.qtest; qore#8665): one source built twice,
# aotspnconflict with AOTSPN_CONFLICT, which adds copies of one of its namespaces to two locations

foreach(_spn_module aotspnprobe aotspnconflict)
    add_library(${_spn_module} MODULE aot-short-path-ns/aotspnprobe-module.cpp)
    add_dependencies(${_spn_module} libqore)
    target_include_directories(${_spn_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_spn_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        $<$<STREQUAL:${_spn_module},aotspnconflict>:AOTSPN_CONFLICT=1>
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_spn_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_spn_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_spn_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()

# --- the module that uses pending class types in the declarations of its classes -------------------
# (see pending-class/pendingprobe-module.cpp and pending-class/*.qtest; qore#7703)

add_library(pendingprobe MODULE pending-class/pendingprobe-module.cpp)
add_dependencies(pendingprobe libqore)
target_include_directories(pendingprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(pendingprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(pendingprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/pendingprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(pendingprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the modules initialized with the legacy AOT module entry point -------------------------------
# (see aot-v1-init/aotv1init-module.cpp and qore/misc/module-loader/module-load-failure-cleanup.qtest): one source
# built twice, with an initialization that fails (aotv1fail) and one that succeeds (aotv1ok)

foreach(_aotv1_module aotv1fail aotv1ok)
    add_library(${_aotv1_module} MODULE aot-v1-init/aotv1init-module.cpp)
    add_dependencies(${_aotv1_module} libqore)
    target_include_directories(${_aotv1_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_aotv1_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        AOTV1_ID=${_aotv1_module}
        AOTV1_NAME="${_aotv1_module}"
        $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
    set_target_properties(${_aotv1_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_aotv1_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_aotv1_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
target_compile_definitions(aotv1fail PRIVATE AOTV1_FAIL=1)
target_compile_definitions(aotv1ok PRIVATE AOTV1_FAIL=0)

# --- the modules for the isolation of the library dependencies of modules (qore#8402) ------------------------------
# (see module-isolation/isomod-module.cpp and module-isolation/module-isolation.qtest): two versions of a test
# library without versioned symbols (libqoreisodep.so.1 and .so.2, as two libprotobuf versions), and one module
# source built five times: isomoda with version 1, isomodb with version 2 and QORE_MODULE_ISOLATED_DEPENDENCIES,
# isomodc with version 2 and without it, isomodd and, on ELF platforms, isomode as isomodb (see below); an allocator
# that interposes the C library's, to preload, a host program of libqore with copy relocations and a tool that writes
# modules with malformed notes (Linux)

foreach(_isodep_version 1 2)
    add_library(qoreisodep${_isodep_version} SHARED module-isolation/isodep.c module-isolation/isodep_impl.c)
    target_compile_definitions(qoreisodep${_isodep_version} PRIVATE ISODEP_VERSION=${_isodep_version})
    set_target_properties(qoreisodep${_isodep_version} PROPERTIES
        OUTPUT_NAME qoreisodep
        VERSION ${_isodep_version}
        SOVERSION ${_isodep_version}
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/isodep${_isodep_version}")
endforeach()

# isomode adds an ELF note to its note segment, so it is built only where modules are ELF objects
set(_isomod_modules isomoda isomodb isomodc isomodd)
if (CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
    list(APPEND _isomod_modules isomode)
endif()
foreach(_isomod_module ${_isomod_modules})
    add_library(${_isomod_module} MODULE module-isolation/isomod-module.cpp)
    add_dependencies(${_isomod_module} libqore)
    target_include_directories(${_isomod_module} PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(${_isomod_module} PRIVATE
        BUILDING_DLL=1
        HAVE_UNIX_CONFIG_H
        PACKAGE_VERSION="${VERSION}"
        ISOMOD_ID=${_isomod_module}
        ISOMOD_NAME="${_isomod_module}")
    set_target_properties(${_isomod_module} PROPERTIES
        PREFIX ""
        SUFFIX "${_cppapi_test_module_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/${_isomod_module}")
    if (CMAKE_HOST_APPLE)
        target_link_options(${_isomod_module} PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
    endif()
endforeach()
target_compile_definitions(isomoda PRIVATE ISOMOD_NS="IsoModA")
target_link_libraries(isomoda PRIVATE qoreisodep1)
target_compile_definitions(isomodb PRIVATE ISOMOD_NS="IsoModB" ISOMOD_ISOLATED=1)
target_link_libraries(isomodb PRIVATE qoreisodep2)
target_compile_definitions(isomodc PRIVATE ISOMOD_NS="IsoModC")
target_link_libraries(isomodc PRIVATE qoreisodep2)
# isomodd: isomodb linked with libqore, as modules built outside the tree are (DT_NEEDED): it sees the data of libqore
# that the qore executable may have a copy of (QCS_DEFAULT)
target_compile_definitions(isomodd PRIVATE ISOMOD_NS="IsoModD" ISOMOD_ISOLATED=1)
target_link_libraries(isomodd PRIVATE qoreisodep2 libqore)
# isomode: isomodb with a note of 8 KiB before its module flags note, in the same note segment (ELF only)
if (TARGET isomode)
    target_sources(isomode PRIVATE module-isolation/isonotepad.c)
    target_compile_definitions(isomode PRIVATE ISOMOD_NS="IsoModE" ISOMOD_ISOLATED=1)
    target_link_libraries(isomode PRIVATE qoreisodep2)
endif()
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # the preloaded allocator forwards to glibc's own allocation functions (__libc_malloc() etc.); Qore isolates
    # modules only with glibc (RTLD_DEEPBIND), so it is not built with another C library (musl)
    include(CheckSymbolExists)
    check_symbol_exists(__GLIBC__ "features.h" QORE_ISOMALLOC_GLIBC)
    if (QORE_ISOMALLOC_GLIBC)
        add_library(qoreisomalloc SHARED module-isolation/isomalloc.c)
        set_target_properties(qoreisomalloc PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/isomalloc")
    endif()
    # the host programs of libqore (see module-isolation/isohost.cpp): isohost, with a copy relocation of
    # QCS_DEFAULT (position-independent, without -fPIC) where the compiler gives position-independent executables
    # copies of data (x86_64; aarch64 reads the data through the GOT), isohost-copy-nopie, the same position-dependent,
    # which has the copy on every architecture, isohost-std, whose only copy relocation is stdout's, isohost-nopie,
    # position-dependent with canonical PLT entries of the allocation functions, and isohost-libfn, position-dependent
    # with a canonical PLT entry of a function of libqore
    foreach(_isohost isohost isohost-copy-nopie isohost-std isohost-nopie isohost-libfn)
        add_executable(${_isohost} module-isolation/isohost.cpp)
        target_include_directories(${_isohost} PRIVATE
            ${CMAKE_BINARY_DIR}
            ${CMAKE_BINARY_DIR}/include
            ${CMAKE_SOURCE_DIR}/include)
        target_compile_definitions(${_isohost} PRIVATE HAVE_UNIX_CONFIG_H)
        target_link_libraries(${_isohost} PRIVATE libqore ${CMAKE_DL_LIBS})
        set_target_properties(${_isohost} PROPERTIES
            POSITION_INDEPENDENT_CODE OFF
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/isomalloc")
    endforeach()
    # the hosts are built with the stack protector, as distributions build programs: with glibc on aarch64, its guard
    # is a global variable of the dynamic linker, of which a position-dependent executable has a copy (qore#8558)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-fstack-protector-strong QORE_ISOHOST_STACK_PROTECTOR)
    if (QORE_ISOHOST_STACK_PROTECTOR)
        foreach(_isohost isohost isohost-copy-nopie isohost-std isohost-nopie isohost-libfn)
            target_compile_options(${_isohost} PRIVATE -fstack-protector-strong)
        endforeach()
    endif()
    foreach(_isohost isohost isohost-std)
        target_compile_options(${_isohost} PRIVATE -fPIE)
        target_link_options(${_isohost} PRIVATE -pie)
    endforeach()
    foreach(_isohost isohost-copy-nopie isohost-nopie isohost-libfn)
        target_compile_options(${_isohost} PRIVATE -fno-PIE)
        target_link_options(${_isohost} PRIVATE -no-pie)
    endforeach()
    target_compile_definitions(isohost PRIVATE ISOHOST_COPY)
    target_compile_definitions(isohost-copy-nopie PRIVATE ISOHOST_COPY)
    target_compile_definitions(isohost-nopie PRIVATE ISOHOST_ALLOC_PTRS)
    target_compile_definitions(isohost-libfn PRIVATE ISOHOST_LIBQORE_PTR)
    # writes copies of a module with malformed module flags notes
    add_executable(isonote module-isolation/isonote.c)
    set_target_properties(isonote PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/isomalloc")
endif()

# qore#8518: host + probe library testing class static data members from an atexit() handler
# registered BEFORE dlopen() loads libqore
if (UNIX)
    add_library(teardownclassstaticsprobe SHARED teardown-class-statics/teardown-class-statics-probe.cpp)
    target_include_directories(teardownclassstaticsprobe PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(teardownclassstaticsprobe PRIVATE HAVE_UNIX_CONFIG_H)
    target_link_libraries(teardownclassstaticsprobe PRIVATE libqore)
    set_target_properties(teardownclassstaticsprobe PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/teardownclassstatics")

    add_executable(teardown-class-statics-host teardown-class-statics/teardown-class-statics-host.cpp)
    target_link_libraries(teardown-class-statics-host PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(teardown-class-statics-host PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/teardownclassstatics")
endif()

# --- the module that blocks in waits of its own with and without QoreQuiescentWaitHelper -------------
# (see quiescent-wait/quiescentwaitprobe-module.cpp and quiescent-wait/quiescent-wait.qtest; qore#8758)

add_library(quiescentwaitprobe MODULE quiescent-wait/quiescentwaitprobe-module.cpp)
add_dependencies(quiescentwaitprobe libqore)
target_include_directories(quiescentwaitprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(quiescentwaitprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
find_package(Threads REQUIRED)
target_link_libraries(quiescentwaitprobe PRIVATE Threads::Threads)
set_target_properties(quiescentwaitprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/quiescentwaitprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(quiescentwaitprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that charges sandbox memory between the registration of its wakeup descriptor and its wait --------
# (see sandbox-limit-wake/sandboxlimitwakeprobe-module.cpp and sandbox-limit-wake/sandbox-limit-wake.qtest; qore#9440)

add_library(sandboxlimitwakeprobe MODULE sandbox-limit-wake/sandboxlimitwakeprobe-module.cpp)
add_dependencies(sandboxlimitwakeprobe libqore)
target_include_directories(sandboxlimitwakeprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(sandboxlimitwakeprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(sandboxlimitwakeprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/sandboxlimitwakeprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(sandboxlimitwakeprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module whose builtin class keeps its private data until the destructors of the object have run -----------
# (see private-data-dtor/privdtorprobe-module.cpp and private-data-dtor/private-data-dtor.qtest; qore#8753)

add_library(privdtorprobe MODULE private-data-dtor/privdtorprobe-module.cpp)
add_dependencies(privdtorprobe libqore)
target_include_directories(privdtorprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(privdtorprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(privdtorprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/privdtorprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(privdtorprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module that registers class descriptors with the API 2.4 function and with the held one ----------------
# (see class-descriptor/descprobe-module.cpp and class-descriptor/class-descriptor.qtest; qore#6948)

add_library(descprobe MODULE class-descriptor/descprobe-module.cpp)
add_dependencies(descprobe libqore)
target_include_directories(descprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(descprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(descprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/descprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(descprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module whose call reference classes name the values that they hold -----------------------------------------
# (see call-reference-values/callrefprobe-module.cpp and call-reference-values/call-reference-values.qtest)

add_library(callrefprobe MODULE call-reference-values/callrefprobe-module.cpp)
add_dependencies(callrefprobe libqore)
target_include_directories(callrefprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(callrefprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(callrefprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/callrefprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(callrefprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# --- the module whose builtin constructor runs the constructors of its base classes itself, with arguments ---------
# (see base-ctor-args/basectorprobe-module.cpp and base-ctor-args/base-ctor-args.qtest; qore#8874)

add_library(basectorprobe MODULE base-ctor-args/basectorprobe-module.cpp)
add_dependencies(basectorprobe libqore)
target_include_directories(basectorprobe PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(basectorprobe PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(basectorprobe PROPERTIES
    PREFIX ""
    SUFFIX "${_cppapi_test_module_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/basectorprobe")
if (CMAKE_HOST_APPLE)
    target_link_options(basectorprobe PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# every module of this directory (all are built for the module API in their file name)
set(_cppapi_test_modules cppapitest cppapiuser cmdctxaware cmdctxlegacy uncontrolledprobe uncontrolledenforce
    uncontrolledaddmethod dsoptprobe dbitargetprobe restrictedbuiltinprobe callsiteprobe parsesinkprobe
    tlpdprobe forkexita forkexitb apicur apiold tdpgmowner aotv1fail aotv1ok pluginordera pluginorderb
    ancestryprobe aotparentprobe aotspnprobe aotspnconflict pendingprobe quiescentwaitprobe sandboxlimitwakeprobe privdtorprobe moddepbase
    moddepuser exportprobe basectorprobe descprobe callrefprobe ${_isomod_modules})
foreach(_cppapi_test_module ${_cppapi_test_modules})
    if (NOT TARGET ${_cppapi_test_module})
        message(FATAL_ERROR "${_cppapi_test_module} in _cppapi_test_modules of ${CMAKE_CURRENT_SOURCE_DIR} is not a "
            "target")
    endif()
    # the modules are not linked with libqore (except isomodd), so they get the include directories of its public
    # headers here (OpenSSL etc.; qore#8642)
    qore_add_libqore_include_dirs(${_cppapi_test_module})
    # remove the files of these modules built for another module API (see qore_remove_stale_module_api_files())
    qore_remove_stale_module_api_files(${_cppapi_test_module})
endforeach()

# a module added to this directory must be added to the list above, or it builds only where libqore's dependencies are
# in a default include path and its files for another module API are left behind (qore#8642); this check sees only the
# targets defined above it, so it must stay at the end of this file
get_property(_cppapi_dir_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_cppapi_dir_target ${_cppapi_dir_targets})
    get_target_property(_cppapi_dir_target_type ${_cppapi_dir_target} TYPE)
    if (_cppapi_dir_target_type STREQUAL "MODULE_LIBRARY" AND NOT _cppapi_dir_target IN_LIST _cppapi_test_modules)
        message(FATAL_ERROR "module ${_cppapi_dir_target} of ${CMAKE_CURRENT_SOURCE_DIR} is missing from "
            "_cppapi_test_modules")
    endif()
endforeach()
