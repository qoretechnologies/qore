# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Idempotently turns the two warnings of ngtcp2's crypto/CMakeLists.txt about the
# OpenSSL forks that the Qore build does not use into status messages.
#
# ngtcp2's ENABLE_OPENSSL builds every OpenSSL-family crypto backend that the
# OpenSSL found supports: ossl (the QUIC API of OpenSSL 3.5 and later), and
# quictls or LibreSSL when OpenSSL is one of those forks.  The Qore build links
# only ngtcp2_crypto_ossl (see the ngtcp2 section of CMakeLists.txt), and its
# OpenSSL is never quictls or LibreSSL, so the two other backends are disabled in
# every Qore build, and ngtcp2 warned about each of them on every configure.
# ngtcp2 has no option to leave them out (ENABLE_OPENSSL covers all three), so the
# messages are patched: they still report the backend, as a status message.  The
# warning about the ossl backend is kept, since that is the backend Qore needs.
#
# The script fails when neither the original nor the patched messages are found,
# so that an ngtcp2 update that changes them is noticed.
#
# Invoked from FetchContent_Declare's PATCH_COMMAND, where the working directory
# is the populated source directory.

set(_qore_ngtcp2_crypto "crypto/CMakeLists.txt")
if (NOT EXISTS "${_qore_ngtcp2_crypto}")
    message(FATAL_ERROR "${_qore_ngtcp2_crypto} not found in ngtcp2 sources")
endif ()
file(READ "${_qore_ngtcp2_crypto}" _qore_ngtcp2_content)
set(_qore_ngtcp2_patched "${_qore_ngtcp2_content}")
foreach (_qore_ngtcp2_fork
        "libngtcp2_crypto_quictls library is disabled due to lack of good quictls"
        "libngtcp2_crypto_libressl library is disabled due to lack of good LibreSSL")
    set(_qore_ngtcp2_warning "message(WARNING \"${_qore_ngtcp2_fork}\")")
    set(_qore_ngtcp2_status "message(STATUS \"${_qore_ngtcp2_fork}\")")
    string(FIND "${_qore_ngtcp2_patched}" "${_qore_ngtcp2_warning}" _qore_ngtcp2_warning_pos)
    string(FIND "${_qore_ngtcp2_patched}" "${_qore_ngtcp2_status}" _qore_ngtcp2_status_pos)
    if (_qore_ngtcp2_warning_pos EQUAL -1 AND _qore_ngtcp2_status_pos EQUAL -1)
        message(FATAL_ERROR "ngtcp2 ${_qore_ngtcp2_crypto} has no message \"${_qore_ngtcp2_fork}\"; "
            "update cmake/PatchNgtcp2OpenSslForkNotices.cmake for this ngtcp2 version")
    endif ()
    string(REPLACE "${_qore_ngtcp2_warning}" "${_qore_ngtcp2_status}"
        _qore_ngtcp2_patched "${_qore_ngtcp2_patched}")
endforeach ()
if (NOT "${_qore_ngtcp2_patched}" STREQUAL "${_qore_ngtcp2_content}")
    file(WRITE "${_qore_ngtcp2_crypto}" "${_qore_ngtcp2_patched}")
endif ()
