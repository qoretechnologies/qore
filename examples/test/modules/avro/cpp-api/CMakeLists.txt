# Test module for the avro C++ API (see include/qore/QoreAvroApi.h).
#
# "avrocppapi" consumes the avro module's C++ API through q_get_module_cpp_api() exactly as an
# out-of-tree consumer does: it includes only the installed <qore/QoreAvroApi.h> and links against
# neither libqore nor the avro module.  It is built into ${CMAKE_BINARY_DIR}/modules/avrocppapi so
# that run_tests.sh puts it on QORE_MODULE_DIR, and it is never installed.

include(${CMAKE_SOURCE_DIR}/cmake/QoreMacros.cmake)

qore_wrap_qpp_value(AVROCPPAPI_QPP_SOURCES ql_avrocppapi.qpp)
add_custom_target(AVROCPPAPI_QPP_GENERATED_FILES DEPENDS qpp ${AVROCPPAPI_QPP_SOURCES})

add_library(avrocppapi MODULE avrocppapi-module.cpp ${AVROCPPAPI_QPP_SOURCES})
add_dependencies(avrocppapi libqore avro AVROCPPAPI_QPP_GENERATED_FILES)
target_include_directories(avrocppapi PRIVATE
    ${CMAKE_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include)
# not linked with libqore, so it gets the include directories of libqore's public headers here (qore#8642)
qore_add_libqore_include_dirs(avrocppapi)
target_compile_definitions(avrocppapi PRIVATE
    BUILDING_DLL=1
    HAVE_UNIX_CONFIG_H
    PACKAGE_VERSION="${VERSION}"
    # DLLLOCAL hides symbols as in every other module (see QORE_BINARY_MODULE_INTERN2 in QoreMacros.cmake)
    $<$<BOOL:${HAVE_GCC_VISIBILITY}>:HAVE_GCC_VISIBILITY=1>)
set_target_properties(avrocppapi PROPERTIES
    PREFIX ""
    SUFFIX "-api-${MODULE_API_MAJOR}.${MODULE_API_MINOR}.qmod"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules/avrocppapi")

if (CMAKE_HOST_APPLE)
    target_link_options(avrocppapi PRIVATE -Wl,-undefined -Wl,dynamic_lookup)
endif()

# remove the files of this module built for another module API (see qore_remove_stale_module_api_files())
qore_remove_stale_module_api_files(avrocppapi)
