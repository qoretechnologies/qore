# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# QoreCheckOpenSslVersion.cmake: fails the configuration when the OpenSSL found is older than the minimum
#
# Qore always builds QUIC and HTTP/3 support, which uses only ngtcp2's ngtcp2_crypto_ossl backend; that backend
# needs the QUIC API of OpenSSL 3.5, so OpenSSL 3.5 is the minimum for every Qore build.  LibreSSL and BoringSSL
# report OpenSSL versions older than that (2.0.0 and 1.1.1), so they are rejected as well; quictls has no
# ngtcp2_crypto_ossl support.
#
# Called right after find_package(OpenSSL REQUIRED) with OPENSSL_VERSION and OPENSSL_INCLUDE_DIR;
# examples/test/cmake/test_openssl_minimum.py runs it in script mode with other versions.

set(QORE_OPENSSL_MIN_VERSION "3.5")

# qore_check_openssl_version(<version> <location>)
# fails the configuration with a message that names the version found (empty if it could not be determined), its
# location, the minimum, the reason and OPENSSL_ROOT_DIR, when the version is older than QORE_OPENSSL_MIN_VERSION
function(qore_check_openssl_version version location)
    set(_qore_ssl_remedy "Qore requires OpenSSL ${QORE_OPENSSL_MIN_VERSION} or later: QUIC and HTTP/3 support, "
        "which every Qore build has, uses ngtcp2's ngtcp2_crypto_ossl backend, which needs the QUIC API of OpenSSL "
        "${QORE_OPENSSL_MIN_VERSION}.  LibreSSL, BoringSSL and quictls are not supported.  Install OpenSSL "
        "${QORE_OPENSSL_MIN_VERSION} or later and set OPENSSL_ROOT_DIR to its installation prefix (ex: "
        "-DOPENSSL_ROOT_DIR=/opt/openssl-${QORE_OPENSSL_MIN_VERSION}).")
    string(JOIN "" _qore_ssl_remedy ${_qore_ssl_remedy})
    if (version STREQUAL "")
        message(FATAL_ERROR "the version of the OpenSSL found in ${location} could not be determined; "
            "${_qore_ssl_remedy}")
    endif()
    if (version VERSION_LESS QORE_OPENSSL_MIN_VERSION)
        message(FATAL_ERROR "OpenSSL ${version} was found in ${location}, but ${_qore_ssl_remedy}")
    endif()
    message(STATUS "OpenSSL ${version} meets the minimum OpenSSL version ${QORE_OPENSSL_MIN_VERSION}")
endfunction()
