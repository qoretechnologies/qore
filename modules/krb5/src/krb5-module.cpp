/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    krb5-module.cpp

    Qore Kerberos Module

    Copyright (C) 2026 Qore Technologies, s.r.o.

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
*/

#include "krb5-module.h"
#include "QC_GssAcceptorContext.h"
#include "QC_GssClientContext.h"
#include "QC_GssCredential.h"
#include "QC_Krb5Context.h"
#include "QC_Krb5Credentials.h"
#include "QC_Krb5CredentialCache.h"
#include "QC_Krb5Keytab.h"
#include "QC_Krb5Principal.h"

#include <qore/QoreForkHandler.h>
#include <qore/QoreSandboxManager.h>

#include <cassert>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <atomic>
#include <random>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static QoreNamespace krb5ns("Qore::Krb5");

TypedHashDecl* hashdeclKrb5KeytabEntryInfo = nullptr;
TypedHashDecl* hashdeclKrb5CredentialsInfo = nullptr;
TypedHashDecl* hashdeclKrb5InitialCredentialsOptions = nullptr;
TypedHashDecl* hashdeclGssAcceptorContextOptions = nullptr;
TypedHashDecl* hashdeclGssClientContextOptions = nullptr;
TypedHashDecl* hashdeclGssStepInfo = nullptr;
TypedHashDecl* hashdeclGssWrapInfo = nullptr;
TypedHashDecl* hashdeclGssUnwrapInfo = nullptr;
TypedHashDecl* hashdeclGssMicInfo = nullptr;
TypedHashDecl* hashdeclGssMicVerifyInfo = nullptr;
TypedHashDecl* hashdeclKrb5CredentialCacheInfo = nullptr;

static void krb5_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);
static void krb5_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void krb5_module_delete();

extern "C" DLLEXPORT void krb5_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "krb5";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "Kerberos 5 and GSSAPI module";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = krb5_module_init;
    mod_info.ns_init = krb5_module_ns_init;
    mod_info.del = krb5_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &krb5ns;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}

DLLLOCAL int krb5_raise_exception(ExceptionSink* xsink, krb5_context ctx, krb5_error_code rc,
        const char* err, const char* context) {
    const char* msg = ctx ? krb5_get_error_message(ctx, rc) : nullptr;
    if (msg) {
        xsink->raiseException(err, "%s: %s (%d)", context, msg, static_cast<int>(rc));
        krb5_free_error_message(ctx, msg);
    } else {
        xsink->raiseException(err, "%s: error code %d", context, static_cast<int>(rc));
    }
    return -1;
}

DLLLOCAL int gss_raise_exception(ExceptionSink* xsink, const char* err, OM_uint32 major, OM_uint32 minor,
        const char* context) {
    OM_uint32 msg_ctx = 0;
    OM_uint32 min_stat = 0;
    gss_buffer_desc status = GSS_C_EMPTY_BUFFER;
    std::string message;

    do {
        gss_display_status(&min_stat, major, GSS_C_GSS_CODE, GSS_C_NO_OID, &msg_ctx, &status);
        if (status.length) {
            if (!message.empty()) {
                message += "; ";
            }
            message.append(static_cast<const char*>(status.value), status.length);
            gss_release_buffer(&min_stat, &status);
        }
    } while (msg_ctx);

    msg_ctx = 0;
    do {
        gss_display_status(&min_stat, minor, GSS_C_MECH_CODE, GSS_C_NO_OID, &msg_ctx, &status);
        if (status.length) {
            if (!message.empty()) {
                message += "; ";
            }
            message.append(static_cast<const char*>(status.value), status.length);
            gss_release_buffer(&min_stat, &status);
        }
    } while (msg_ctx);

    if (message.empty()) {
        message = "unknown GSSAPI error";
    }

    xsink->raiseException(err, "%s: %s (major=%u minor=%u)", context, message.c_str(),
        static_cast<unsigned int>(major), static_cast<unsigned int>(minor));
    return -1;
}

static int from_hex(unsigned char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

int krb5_check_no_nul(const QoreString* str, const char* what, const char* what_plural, const char* err,
        bool secret, ExceptionSink* xsink) {
    if (!secret) {
        return q_check_no_nul(str->c_str(), str->size(), what, what_plural, err, xsink);
    }
    if (!q_check_no_nul(str->c_str(), str->size())) {
        return 0;
    }
    xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("%s contains a NUL character; %s cannot contain "
        "NUL characters", what, what_plural));
    return -1;
}

DLLLOCAL bool decode_hex(const char* str, std::vector<unsigned char>& out, ExceptionSink* xsink,
        const char* err, const char* context) {
    size_t len = strlen(str);
    if (len % 2) {
        xsink->raiseException(err, "%s: hex string must have even length", context);
        return false;
    }

    out.reserve(len / 2);
    for (size_t i = 0; i < len; i += 2) {
        if (i && !(i % 200) && qore_check_cancel(xsink, context)) {
            return false;
        }

        int hi = from_hex(str[i]);
        int lo = from_hex(str[i + 1]);
        if (hi < 0 || lo < 0) {
            xsink->raiseException(err, "%s: invalid hex character at position %d", context, static_cast<int>(i));
            return false;
        }
        out.push_back((hi << 4) | lo);
    }
    return true;
}

DLLLOCAL bool decode_hex(const char* str, std::vector<unsigned char>& out, ExceptionSink* xsink,
        const char* context) {
    return decode_hex(str, out, xsink, "KRB5-TOKEN-ERROR", context);
}

DLLLOCAL QoreStringNode* encode_hex(const unsigned char* ptr, size_t len, ExceptionSink* xsink,
        const char* context) {
    static const char* digits = "0123456789abcdef";
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode);
    str->allocate(len * 2);
    for (size_t i = 0; i < len; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, context)) {
            return nullptr;
        }

        str->concat(digits[(ptr[i] >> 4) & 0x0f]);
        str->concat(digits[ptr[i] & 0x0f]);
    }
    return str.release();
}

// RAII wrapper that always releases a gss_buffer_desc on scope exit, including on error paths.
class GssBufferHolder {
public:
    gss_buffer_desc buf = GSS_C_EMPTY_BUFFER;

    DLLLOCAL GssBufferHolder() = default;
    DLLLOCAL ~GssBufferHolder() {
        if (buf.length || buf.value) {
            OM_uint32 min_stat = 0;
            gss_release_buffer(&min_stat, &buf);
        }
    }

    DLLLOCAL gss_buffer_desc* operator&() { return &buf; }
    DLLLOCAL gss_buffer_desc* get() { return &buf; }

    GssBufferHolder(const GssBufferHolder&) = delete;
    GssBufferHolder& operator=(const GssBufferHolder&) = delete;
};

class SecureBytes : public std::vector<unsigned char> {
public:
    DLLLOCAL ~SecureBytes() {
        if (!empty()) {
            // Avoid leaving decoded key material in heap memory after transfer to krb5 structures.
            volatile unsigned char* p = data();
            for (size_t i = 0; i < size(); ++i) {
                p[i] = 0;
            }
        }
    }

    SecureBytes(const SecureBytes&) = delete;
    SecureBytes& operator=(const SecureBytes&) = delete;
    SecureBytes() = default;
};

class Krb5CredentialCacheCursorHolder {
public:
    krb5_context ctx = nullptr;
    krb5_ccache cache = nullptr;
    krb5_cc_cursor cursor = nullptr;
    bool active = false;

    DLLLOCAL Krb5CredentialCacheCursorHolder(krb5_context ctx, krb5_ccache cache) : ctx(ctx), cache(cache) {
    }

    DLLLOCAL ~Krb5CredentialCacheCursorHolder() {
        close();
    }

    DLLLOCAL krb5_error_code start() {
        krb5_error_code rc = krb5_cc_start_seq_get(ctx, cache, &cursor);
        active = !rc;
        return rc;
    }

    DLLLOCAL void close() {
        if (active) {
            krb5_cc_end_seq_get(ctx, cache, &cursor);
            active = false;
        }
    }

    Krb5CredentialCacheCursorHolder(const Krb5CredentialCacheCursorHolder&) = delete;
    Krb5CredentialCacheCursorHolder& operator=(const Krb5CredentialCacheCursorHolder&) = delete;
};

class Krb5KeytabCursorHolder {
public:
    krb5_context ctx = nullptr;
    krb5_keytab keytab = nullptr;
    krb5_kt_cursor cursor = nullptr;
    bool active = false;

    DLLLOCAL Krb5KeytabCursorHolder(krb5_context ctx, krb5_keytab keytab) : ctx(ctx), keytab(keytab) {
    }

    DLLLOCAL ~Krb5KeytabCursorHolder() {
        close();
    }

    DLLLOCAL krb5_error_code start() {
        krb5_error_code rc = krb5_kt_start_seq_get(ctx, keytab, &cursor);
        active = !rc;
        return rc;
    }

    DLLLOCAL void close() {
        if (active) {
            krb5_kt_end_seq_get(ctx, keytab, &cursor);
            active = false;
        }
    }

    Krb5KeytabCursorHolder(const Krb5KeytabCursorHolder&) = delete;
    Krb5KeytabCursorHolder& operator=(const Krb5KeytabCursorHolder&) = delete;
};

class Krb5PrincipalHolder {
public:
    krb5_context ctx = nullptr;
    krb5_principal principal = nullptr;

    DLLLOCAL explicit Krb5PrincipalHolder(krb5_context ctx) : ctx(ctx) {
    }

    DLLLOCAL ~Krb5PrincipalHolder() {
        if (principal) {
            krb5_free_principal(ctx, principal);
        }
    }

    DLLLOCAL krb5_principal* out() {
        return &principal;
    }

    DLLLOCAL krb5_principal release() {
        krb5_principal rv = principal;
        principal = nullptr;
        return rv;
    }

    Krb5PrincipalHolder(const Krb5PrincipalHolder&) = delete;
    Krb5PrincipalHolder& operator=(const Krb5PrincipalHolder&) = delete;
};

class Krb5CredsContentsHolder {
public:
    krb5_context ctx = nullptr;
    krb5_creds* creds = nullptr;

    DLLLOCAL Krb5CredsContentsHolder(krb5_context ctx, krb5_creds* creds) : ctx(ctx), creds(creds) {
    }

    DLLLOCAL ~Krb5CredsContentsHolder() {
        if (creds) {
            krb5_free_cred_contents(ctx, creds);
        }
    }

    Krb5CredsContentsHolder(const Krb5CredsContentsHolder&) = delete;
    Krb5CredsContentsHolder& operator=(const Krb5CredsContentsHolder&) = delete;
};

class Krb5CccolCursorHolder {
public:
    krb5_context ctx = nullptr;
    krb5_cccol_cursor cursor = nullptr;
    bool active = false;

    DLLLOCAL explicit Krb5CccolCursorHolder(krb5_context ctx) : ctx(ctx) {
    }

    DLLLOCAL ~Krb5CccolCursorHolder() {
        close();
    }

    DLLLOCAL krb5_error_code start() {
        krb5_error_code rc = krb5_cccol_cursor_new(ctx, &cursor);
        active = !rc;
        return rc;
    }

    DLLLOCAL void close() {
        if (active) {
            krb5_cccol_cursor_free(ctx, &cursor);
            active = false;
        }
    }

    Krb5CccolCursorHolder(const Krb5CccolCursorHolder&) = delete;
    Krb5CccolCursorHolder& operator=(const Krb5CccolCursorHolder&) = delete;
};

DLLLOCAL bool krb5_is_empty_cache_error(krb5_error_code rc) {
    return rc == KRB5_FCC_NOFILE || rc == KRB5_CC_NOTFOUND || rc == KRB5_CC_END;
}

static bool krb5_cache_backend_uses_filesystem(const char* type) {
    return !strcmp(type, "FILE") || !strcmp(type, "DIR");
}

static bool krb5_cache_backend_is_non_filesystem(const char* type) {
    return !strcmp(type, "MEMORY") || !strcmp(type, "API") || !strcmp(type, "KCM")
        || !strcmp(type, "KEYRING") || !strcmp(type, "MSLSA");
}

//! The namespace of the credential caches that are not file based of the code that calls the module (qore#7671)
/** Such caches (\c MEMORY, \c KEYRING) are shared by name in the process or by the OS user: the caches of code that a
    sandbox governs are kept per isolation domain, with names that start with a prefix of its own, and the caches of
    other code are not visible to it.  The domain is the isolation domain of the caller (qore_caller_isolation_domain())
    or, for a sandbox without one, the caller's Program, whose ID is never reused.
*/
struct Krb5CacheNamespace {
    //! true if a sandbox governs the caller
    bool sandboxed = false;
    //! the prefix of the names of the caller's caches
    std::string prefix;
    //! true if the namespace is that of the caller's Program (a sandbox without an isolation domain), whose ID is
    //! unique only in the process
    bool by_program = false;
};

static void krb5_append_hex(std::string& out, const std::string& in) {
    static const char digits[] = "0123456789abcdef";
    for (unsigned char c : in) {
        out += digits[c >> 4];
        out += digits[c & 0xf];
    }
}

//! Gets the namespace of the caches of the caller; returns -1 if an exception was raised
static int krb5_cache_namespace(Krb5CacheNamespace& ns, ExceptionSink* xsink, const char* context) {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return 0;
    }
    ns.sandboxed = true;
    std::string domain = qore_caller_isolation_domain();
    if (qore_isolation_domain_is_mixed(domain)) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the code belongs to more than one isolation domain, which "
            "have no credential caches in common", context);
        return -1;
    }
    ns.prefix = "qore-sandbox-";
    if (!domain.empty()) {
        ns.prefix += 'd';
        krb5_append_hex(ns.prefix, domain);
    } else {
        qore_program_id_t id;
        if (qore_get_caller_program_id(id)) {
            xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the code that calls the module is not known, so its "
                "credential caches cannot be kept apart from those of other code", context);
            return -1;
        }
        ns.prefix += 'p';
        ns.prefix += std::to_string(id);
        ns.by_program = true;
    }
    ns.prefix += '-';
    return 0;
}

//! Splits a credential cache name into its type and residual, as MIT Kerberos does (a name without a type is a file)
static void krb5_split_cache_name(const char* name, std::string& type, std::string& residual) {
    const char* colon = strchr(name, ':');
    if (colon && colon != name && !memchr(name, '/', colon - name)) {
        type.assign(name, colon - name);
        residual = colon + 1;
    } else {
        type = "FILE";
        residual = name;
    }
}

//! The index of the collection name in a \c KEYRING residual of a keyring that only the process has, or npos
/** The \c process and \c thread keyrings belong to the process; the \c session, \c user and \c persistent
    keyrings, and a legacy name (a cache in the session keyring, which MIT Kerberos gives as \c legacy:name:name), are
    shared with the other processes of the session or of the OS user, where a name of an isolation domain does not
    keep a cache apart: they are not used for code that a sandbox governs
*/
static size_t krb5_keyring_name_offset(const std::string& residual) {
    size_t colon = residual.find(':');
    if (colon == std::string::npos) {
        return std::string::npos;
    }
    std::string kind = residual.substr(0, colon);
    if (kind == "process" || kind == "thread") {
        return colon + 1;
    }
    return std::string::npos;
}

//! Gives the name of the cache of the caller's namespace that the name that it gives refers to
/** File based caches keep their names (the filesystem sandbox applies); the caches that cannot be kept apart per
    isolation domain (\c API, \c KCM, \c MSLSA, persistent \c KEYRING caches) are refused

    @return 0 for success, -1 if an exception was raised
*/
static int krb5_map_cache_name(const char* name, const Krb5CacheNamespace& ns, std::string& out, ExceptionSink* xsink,
        const char* context) {
    if (!ns.sandboxed) {
        out = name;
        return 0;
    }
    std::string type, residual;
    krb5_split_cache_name(name, type, residual);
    if (type == "FILE" || type == "DIR") {
        out = name;
        return 0;
    }
    if (type == "MEMORY") {
        out = "MEMORY:" + ns.prefix + residual;
        return 0;
    }
    if (type == "KEYRING") {
        size_t off = krb5_keyring_name_offset(residual);
        if (off != std::string::npos) {
            // the collection, and the cache name in it if one is given (kind:coll:name), get the prefix, as the names
            // given back leave it out of both (see krb5_visible_cache_name())
            std::string rest = residual.substr(off);
            size_t sub = rest.find(':');
            if (sub != std::string::npos) {
                rest = rest.substr(0, sub + 1) + ns.prefix + rest.substr(sub + 1);
            }
            out = "KEYRING:" + residual.substr(0, off) + ns.prefix + rest;
            return 0;
        }
    }
    xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: credential cache '%s' cannot be kept apart for the isolation "
        "domain of the code that a sandbox governs: only file, memory and process or thread keyring caches can be "
        "used", context, name);
    return -1;
}

//! Returns true if a cache that is not file based belongs to the namespace of the caller
static bool krb5_cache_in_namespace(const char* type, const char* name, const Krb5CacheNamespace& ns) {
    if (!strcmp(type, "MEMORY")) {
        return !strncmp(name, ns.prefix.c_str(), ns.prefix.size());
    }
    if (!strcmp(type, "KEYRING")) {
        std::string residual(name);
        size_t off = krb5_keyring_name_offset(residual);
        return off != std::string::npos && !residual.compare(off, ns.prefix.size(), ns.prefix);
    }
    return false;
}

//! Removes a leading prefix from \a s at \a pos
static void krb5_strip_at(std::string& s, size_t pos, const std::string& prefix) {
    if (!s.compare(pos, prefix.size(), prefix)) {
        s.erase(pos, prefix.size());
    }
}

//! Gives the name of a cache of the namespace \a prefix as the code of that namespace named it
/** \a name is a residual (\a full false) or a full name (\c TYPE:residual); only \c MEMORY and \c KEYRING names
    have the prefix: at the start of a \c MEMORY residual, and at the start of the collection and of the cache name of
    a \c KEYRING residual (\c kind:coll:name: MIT Kerberos gives \c kind:coll as \c kind:coll:coll)
*/
static std::string krb5_visible_cache_name(const char* type, const std::string& name, const std::string& prefix,
        bool full) {
    if (prefix.empty() || !type) {
        return name;
    }
    std::string rv = name;
    size_t start = 0;
    if (full) {
        size_t colon = rv.find(':');
        if (colon == std::string::npos) {
            return rv;
        }
        start = colon + 1;
    }
    if (!strcmp(type, "MEMORY")) {
        krb5_strip_at(rv, start, prefix);
    } else if (!strcmp(type, "KEYRING")) {
        size_t off = krb5_keyring_name_offset(rv.substr(start));
        if (off != std::string::npos) {
            krb5_strip_at(rv, start + off, prefix);
            size_t colon = rv.find(':', start + off);
            if (colon != std::string::npos) {
                krb5_strip_at(rv, colon + 1, prefix);
            }
        }
    }
    return rv;
}

//! The prefix to leave out of the names of a cache that code of the namespace \a opened opened: that of the caller
//! if it is the same namespace, or none (another caller sees the real name of the cache)
static std::string krb5_caller_visible_prefix(const std::string& opened) {
    if (opened.empty()) {
        return opened;
    }
    Krb5CacheNamespace ns;
    ExceptionSink xsink;
    if (krb5_cache_namespace(ns, &xsink, "getting a credential cache name")) {
        xsink.clear();
        return std::string();
    }
    return ns.prefix == opened ? opened : std::string();
}

//! Returns true if the calling code may use a credential of the host: the process's default credential cache,
//! keytab or GSSAPI credential, or a credential store that is not a file of its own (qore#6844)
/** Code that may not receive host secrets (see qore_caller_may_receive_host_secrets(): code restricted from external
    information, also through a lent object, and sandboxed code, unless the host grants it) gets none; fails closed
*/
static bool krb5_caller_may_use_host_credentials() {
#ifdef QORE_HAVE_CALLER_AMBIENT_PREDICATES
    return qore_caller_may_receive_host_secrets();
#else
    // a libqore that cannot evaluate the rule: fail closed
    return false;
#endif
}

bool krb5_caller_may_read_host_config() {
#ifdef QORE_HAVE_CALLER_AMBIENT_PREDICATES
    return qore_caller_may_read_external_info();
#else
    // a libqore that cannot evaluate the rule: fail closed
    return false;
#endif
}

//! Raises \a err and returns false if the calling code may not use a credential of the host (qore#6844)
static bool krb5_check_host_credential(ExceptionSink* xsink, const char* err, const char* what) {
    if (krb5_caller_may_use_host_credentials()) {
        return true;
    }
    xsink->raiseException(err, "%s: the host's Kerberos credentials are not available to the calling code; give a "
        "credential cache or keytab of its own", what);
    return false;
}

//! Checks a credential store that the calling code names when it may not use the host's credentials (qore#6844)
/** Only a memory store, and a file store that the calling code may use itself (it is not restricted from the file
    system, also through a lent object), are its own; the other backends (KCM, KEYRING, API, MSLSA) hold the host's
    credentials
*/
static bool krb5_check_named_store(bool filesystem, bool memory, const char* err, const char* kind, const char* type,
        ExceptionSink* xsink, const char* context) {
    if (krb5_caller_may_use_host_credentials()) {
        return true;
    }
    if (memory) {
        return true;
    }
    if (!filesystem) {
        xsink->raiseException(err, "%s: %s backend '%s' holds the host's credentials, which are not available to the "
            "calling code", context, kind, type);
        return false;
    }
#ifdef QORE_HAVE_CALLER_AMBIENT_PREDICATES
    if (qore_caller_lent_to_restricts_domain(QDOM_FILESYSTEM)) {
        xsink->raiseException(err, "%s: a %s file cannot be used by code restricted from the file system", context,
            kind);
        return false;
    }
#endif
    return true;
}

//! Raises \a err and returns false if the default credential store that the calling code gets is the host's and
//! the calling code may not use the host's credentials (qore#6844)
/** The default credential cache and keytab of code that a sandbox governs are memory stores of its isolation domain
    (qore#7671, qore#7736), which are its own and not the host's; the default stores of other code are the host's,
    which only code that may receive the host's secrets gets
*/
static bool krb5_check_default_store(ExceptionSink* xsink, const char* err, const char* what) {
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, what)) {
        return false;
    }
    return ns.sandboxed || krb5_check_host_credential(xsink, err, what);
}

static bool krb5_check_cache_access(krb5_context ctx, krb5_ccache cache, int mode, ExceptionSink* xsink,
        const char* context) {
    {
        const char* type = krb5_cc_get_type(ctx, cache);
        bool own = type && !strcmp(type, "MEMORY");
        if (!own && type && !strcmp(type, "KEYRING") && !krb5_caller_may_use_host_credentials()) {
            // a process or thread keyring cache of the isolation domain of code that a sandbox governs is its own
            // (qore#7671); other keyring caches hold the host's credentials (qore#6844)
            Krb5CacheNamespace ns;
            if (krb5_cache_namespace(ns, xsink, context)) {
                return false;
            }
            const char* name = krb5_cc_get_name(ctx, cache);
            own = ns.sandboxed && name && krb5_cache_in_namespace(type, name, ns);
        }
        if (type && *type && !krb5_check_named_store(krb5_cache_backend_uses_filesystem(type), own,
                "KRB5-CACHE-ERROR", "credential cache", type, xsink, context)) {
            return false;
        }
        if ((!type || !*type) && !krb5_caller_may_use_host_credentials()) {
            xsink->raiseException("KRB5-CACHE-ERROR", "%s: credential cache metadata is unavailable", context);
            return false;
        }
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return true;
    }

    const char* type = krb5_cc_get_type(ctx, cache);
    const char* name = krb5_cc_get_name(ctx, cache);
    if (!type || !*type || !name || !*name) {
        xsink->raiseException("KRB5-CACHE-ERROR", "%s: credential cache metadata is unavailable", context);
        return false;
    }

    if (krb5_cache_backend_uses_filesystem(type)) {
        return smh->checkFilesystemAccess(name, mode, xsink);
    }

    if (krb5_cache_backend_is_non_filesystem(type)) {
        // only a cache of the caller's isolation domain (qore#7671)
        Krb5CacheNamespace ns;
        if (krb5_cache_namespace(ns, xsink, context)) {
            return false;
        }
        if (krb5_cache_in_namespace(type, name, ns)) {
            return true;
        }
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the %s credential cache belongs to other code than the "
            "code that a sandbox governs, and is not visible to it", context, type);
        return false;
    }

    xsink->raiseException("KRB5-SANDBOX-ERROR",
        "%s: credential cache backend '%s' is not supported in sandboxed mode", context, type);
    return false;
}

static bool krb5_keytab_backend_uses_filesystem(const char* type) {
    return !strcmp(type, "FILE") || !strcmp(type, "WRFILE") || !strcmp(type, "DIR");
}

static bool krb5_keytab_backend_is_non_filesystem(const char* type) {
    return !strcmp(type, "MEMORY");
}

static const char* krb5_keytab_filesystem_path(const char* full_name) {
    const char* delim = strchr(full_name, ':');
    return delim ? delim + 1 : full_name;
}

static bool krb5_check_keytab_access(krb5_context ctx, krb5_keytab keytab, int mode, ExceptionSink* xsink,
        const char* context) {
    {
        const char* type = krb5_kt_get_type(ctx, keytab);
        if (type && *type && !krb5_check_named_store(krb5_keytab_backend_uses_filesystem(type),
                krb5_keytab_backend_is_non_filesystem(type), "KRB5-KEYTAB-ERROR", "keytab", type, xsink, context)) {
            return false;
        }
        if ((!type || !*type) && !krb5_caller_may_use_host_credentials()) {
            xsink->raiseException("KRB5-KEYTAB-ERROR", "%s: keytab metadata is unavailable", context);
            return false;
        }
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return true;
    }

    const char* type = krb5_kt_get_type(ctx, keytab);
    if (!type || !*type) {
        xsink->raiseException("KRB5-KEYTAB-ERROR", "%s: keytab metadata is unavailable", context);
        return false;
    }

    char name[MAX_KEYTAB_NAME_LEN] = {0};
    krb5_error_code rc = krb5_kt_get_name(ctx, keytab, name, sizeof(name));
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "getting keytab name for sandbox check");
        return false;
    }

    if (krb5_keytab_backend_uses_filesystem(type)) {
        return smh->checkFilesystemAccess(krb5_keytab_filesystem_path(name), mode, xsink);
    }

    if (krb5_keytab_backend_is_non_filesystem(type)) {
        // only a keytab of the caller's isolation domain (qore#7736): memory keytabs are shared by name in the
        // process, as memory credential caches are (qore#7671)
        Krb5CacheNamespace ns;
        if (krb5_cache_namespace(ns, xsink, context)) {
            return false;
        }
        const char* residual = strchr(name, ':');
        residual = residual ? residual + 1 : name;
        if (!strncmp(residual, ns.prefix.c_str(), ns.prefix.size())) {
            return true;
        }
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the %s keytab belongs to other code than the code that a "
            "sandbox governs, and is not visible to it", context, type);
        return false;
    }

    xsink->raiseException("KRB5-SANDBOX-ERROR",
        "%s: keytab backend '%s' is not supported in sandboxed mode", context, type);
    return false;
}

//! Gives the name of the keytab of the caller's namespace that a keytab name that it gives refers to (qore#7736)
/** File based keytabs keep their names (the filesystem sandbox applies); a \c MEMORY keytab name refers to a keytab
    of the caller's isolation domain; other keytab types are refused by the access check

*/
static void krb5_map_keytab_name(const char* name, const Krb5CacheNamespace& ns, std::string& out) {
    out = name;
    if (!ns.sandboxed) {
        return;
    }
    std::string type, residual;
    krb5_split_cache_name(name, type, residual);
    if (type == "MEMORY") {
        out = "MEMORY:" + ns.prefix + residual;
    }
}

//! A file keytab that code that a sandbox governs uses, as the file that the module opened and checked (qore#7767)
/** The library opens a \c FILE keytab by name at every use, following links: for an acceptor credential made from
    it, at every context that the credential accepts, long after the module checked the name against the filesystem
    policy.  Code that may change the entries on the path (the sandboxed code itself, or code of another sandbox)
    could replace the file in the meantime, for example with a link to another keytab, and the library would use the
    keys of that keytab.

    The module therefore opens the file once for each operation, in the directory that it opened, without following
    a link at the last component, checks the policy for the canonical path of the file that it opened, refuses a file
    that is not a regular file with one link, and gives the library only that file:
    - for an operation that reads the keytab, a \c MEMORY keytab of the module with a copy of its entries, which an
      acceptor credential keeps; its name is outside the names of the keytabs of every isolation domain
      (\c qore-krb5-file-keytab-<n>, where the \c MEMORY keytabs of code that a sandbox governs are
      \c qore-sandbox-<domain>-<name>), so no code that a sandbox governs can open it
    - for an operation that writes the keytab, the open descriptor (\c /proc/self/fd/N on Linux, \c /dev/fd/N
      elsewhere), which the library writes in place
*/
class Krb5PinnedKeytab {
public:
    //! the keytab that the library uses: a copy of the entries for a read, the descriptor's file for a write, or
    //! nullptr if the caller's keytab is used as it is (no sandbox, or not a file keytab)
    krb5_keytab keytab = nullptr;
    //! the name of \c keytab
    std::string name;
    //! true if the file does not exist (a read that allows it)
    bool missing = false;

    DLLLOCAL explicit Krb5PinnedKeytab(krb5_context ctx) : ctx(ctx) {
    }

    DLLLOCAL ~Krb5PinnedKeytab() {
        if (keytab) {
            krb5_kt_close(ctx, keytab);
        }
        if (fd >= 0) {
            ::close(fd);
        }
    }

    //! Gives the keytab to use for a caller's keytab
    DLLLOCAL krb5_keytab use(krb5_keytab orig) const {
        return keytab ? keytab : orig;
    }

    //! Moves the file offset of the descriptor to the start before the library opens the file: the library reads
    //! the header from the offset where it opens the file, and /dev/fd/N on macOS shares the offset with the
    //! descriptor
    DLLLOCAL void rewind() const {
        if (fd >= 0) {
            lseek(fd, 0, SEEK_SET);
        }
    }

    //! Opens and checks a file keytab of code that a sandbox governs, for the access \a mode (QSEC_*)
    /** Does nothing for code that no sandbox governs and for keytabs that are not file keytabs

        @param orig the keytab of the caller
        @param mode the access (QSEC_*) that the caller's policy must allow
        @param allow_missing if true, a file that does not exist sets \c missing; otherwise an exception is raised

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int pin(krb5_keytab orig, int mode, bool allow_missing, ExceptionSink* xsink, const char* context);

    Krb5PinnedKeytab(const Krb5PinnedKeytab&) = delete;
    Krb5PinnedKeytab& operator=(const Krb5PinnedKeytab&) = delete;

private:
    krb5_context ctx;
    //! the descriptor of the file
    int fd = -1;

    DLLLOCAL int openFile(const std::string& given, const std::string& path, int mode, bool& retry,
        ExceptionSink* xsink, const char* context);
    DLLLOCAL int copy(krb5_keytab file, ExceptionSink* xsink, const char* context);
};

//! Gives the name of a new MEMORY keytab of the module, which no code that a sandbox governs can open (qore#7767)
static std::string krb5_module_keytab_name() {
    static std::atomic<uint64_t> count(0);
    return "MEMORY:qore-krb5-file-keytab-" + std::to_string(++count);
}

//! Closes a descriptor at the end of a block
class Krb5FdHolder {
public:
    int fd;

    DLLLOCAL explicit Krb5FdHolder(int fd) : fd(fd) {
    }

    DLLLOCAL ~Krb5FdHolder() {
        if (fd >= 0) {
            ::close(fd);
        }
    }

    DLLLOCAL int release() {
        int rv = fd;
        fd = -1;
        return rv;
    }

    Krb5FdHolder(const Krb5FdHolder&) = delete;
    Krb5FdHolder& operator=(const Krb5FdHolder&) = delete;
};

int Krb5PinnedKeytab::pin(krb5_keytab orig, int mode, bool allow_missing, ExceptionSink* xsink,
        const char* context) {
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (!smh) {
            return 0;
        }
    }
    const char* type = krb5_kt_get_type(ctx, orig);
    if (!type || (strcmp(type, "FILE") && strcmp(type, "WRFILE"))) {
        return 0;
    }
    char kt_name[MAX_KEYTAB_NAME_LEN] = {0};
    krb5_error_code rc = krb5_kt_get_name(ctx, orig, kt_name, sizeof(kt_name));
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "getting keytab name");
    }
    std::string given = krb5_keytab_filesystem_path(kt_name);
    // a link at the last component that the name has now is followed: the canonical path is checked, and the file
    // is opened without following a link there; a change in the meantime is retried
    for (unsigned i = 0; i < 8; ++i) {
        std::string path = given;
        char* real = realpath(given.c_str(), nullptr);
        if (real) {
            path = real;
            free(real);
        }
        bool retry = false;
        if (openFile(given, path, mode, retry, xsink, context)) {
            return -1;
        }
        if (!retry) {
            break;
        }
    }
    if (fd < 0) {
        if (!missing) {
            xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the keytab file '%s' changed while it was opened, or "
                "is a link that cannot be resolved", context, given.c_str());
            return -1;
        }
        if (!allow_missing) {
            xsink->raiseException("KRB5-KEYTAB-ERROR", "%s: the keytab file '%s' does not exist", context,
                given.c_str());
            return -1;
        }
        return 0;
    }

    // the library opens the descriptor's file, never the name
    char fd_name[64];
#ifdef __linux__
    snprintf(fd_name, sizeof fd_name, "/proc/self/fd/%d", fd);
#else
    snprintf(fd_name, sizeof fd_name, "/dev/fd/%d", fd);
#endif
    std::string file_name = (!strcmp(type, "WRFILE") ? "WRFILE:" : "FILE:") + std::string(fd_name);
    krb5_keytab file = nullptr;
    rc = krb5_kt_resolve(ctx, file_name.c_str(), &file);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", context);
    }
    if (mode & (QSEC_WRITE | QSEC_CREATE | QSEC_DELETE)) {
        keytab = file;
        name = file_name;
        return 0;
    }
    int rv = copy(file, xsink, context);
    krb5_kt_close(ctx, file);
    return rv;
}

int Krb5PinnedKeytab::openFile(const std::string& given, const std::string& path, int mode, bool& retry,
        ExceptionSink* xsink, const char* context) {
    size_t slash = path.rfind('/');
    std::string dir = slash == std::string::npos ? std::string(".") : (slash ? path.substr(0, slash) : "/");
    std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
    if (base.empty() || base == "." || base == "..") {
        xsink->raiseException("KRB5-KEYTAB-ERROR", "%s: the keytab name '%s' does not name a file", context,
            given.c_str());
        return -1;
    }
    bool write = mode & (QSEC_WRITE | QSEC_CREATE | QSEC_DELETE);
    // the module's own descriptors never take a standard descriptor number (qore#8540)
    Krb5FdHolder dfd(q_move_from_standard_descriptor(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
    if (dfd.fd < 0) {
        if (errno == ENOENT && !write) {
            missing = true;
            return 0;
        }
        xsink->raiseErrnoException("KRB5-KEYTAB-ERROR", errno, "%s: cannot open the directory of the keytab file "
            "'%s'", context, given.c_str());
        return -1;
    }
    // the canonical path of the directory opened, for the policy check of the file in it
    std::string canon;
    {
        char* real = realpath(dir.c_str(), nullptr);
        if (real) {
            canon = real;
            free(real);
        }
    }
    struct stat dst, cst;
    if (canon.empty() || fstat(dfd.fd, &dst) || stat(canon.c_str(), &cst) || dst.st_dev != cst.st_dev
        || dst.st_ino != cst.st_ino) {
        retry = true;
        return 0;
    }
    if (canon.back() != '/') {
        canon += '/';
    }
    canon += base;
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        // errors name the file as given, not the file reached
        ExceptionSink check;
        if (smh && !smh->checkFilesystemAccess(canon.c_str(), mode, &check)) {
            QoreValue err = check.getExceptionErr();
            QoreStringValueHelper err_str(err);
            std::string code = err_str->empty() ? std::string("FILESYSTEM-ACCESS-DENIED")
                : std::string(err_str->c_str());
            check.clear();
            xsink->raiseException(code.c_str(), "%s: access to the keytab file '%s' denied: the file opened is not "
                "permitted by the security policy", context, given.c_str());
            return -1;
        }
    }
    int flags = (write ? O_RDWR : O_RDONLY) | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;
    Krb5FdHolder f(q_move_from_standard_descriptor(openat(dfd.fd, base.c_str(), flags)));
    if (f.fd < 0 && errno == ENOENT && (mode & QSEC_CREATE)) {
        // a new file, as the library creates one
        f.fd = q_move_from_standard_descriptor(openat(dfd.fd, base.c_str(), flags | O_CREAT | O_EXCL, 0600));
        if (f.fd < 0 && errno == EEXIST) {
            retry = true;
            return 0;
        }
    }
    if (f.fd < 0) {
        if (errno == ENOENT && !write) {
            missing = true;
            return 0;
        }
        if (errno == ELOOP) {
            // a link at the last component, put there after realpath()
            retry = true;
            return 0;
        }
        xsink->raiseErrnoException("KRB5-KEYTAB-ERROR", errno, "%s: cannot open the keytab file '%s'", context,
            given.c_str());
        return -1;
    }
    struct stat st;
    // a regular file with one link: another link to it could be in a directory that the policy does not allow
    if (fstat(f.fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the keytab file '%s' is not a regular file with one link",
            context, given.c_str());
        return -1;
    }
    int fl = fcntl(f.fd, F_GETFL);
    if (fl != -1) {
        fcntl(f.fd, F_SETFL, fl & ~O_NONBLOCK);
    }
    if (!st.st_size && (mode & QSEC_CREATE)) {
        // the header of an empty keytab file (version 0x502), as the library writes it in a file that it creates
        static const unsigned char header[2] = {0x05, 0x02};
        if (pwrite(f.fd, header, sizeof header, 0) != static_cast<ssize_t>(sizeof header)) {
            xsink->raiseErrnoException("KRB5-KEYTAB-ERROR", errno, "%s: cannot write the keytab file '%s'", context,
                given.c_str());
            return -1;
        }
    }
    fd = f.release();
    missing = false;
    return 0;
}

int Krb5PinnedKeytab::copy(krb5_keytab file, ExceptionSink* xsink, const char* context) {
    // the entries in the order of the file: a MEMORY keytab gives the entry added last first
    struct Entries {
        krb5_context ctx;
        std::vector<krb5_keytab_entry> list;

        ~Entries() {
            for (krb5_keytab_entry& e : list) {
                krb5_free_keytab_entry_contents(ctx, &e);
            }
        }
    } entries = {ctx, {}};
    {
        rewind();
        Krb5KeytabCursorHolder cursor(ctx, file);
        krb5_error_code rc = cursor.start();
        if (rc) {
            return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", context);
        }
        while (true) {
            krb5_keytab_entry entry;
            memset(&entry, 0, sizeof(entry));
            rc = krb5_kt_next_entry(ctx, file, &entry, &cursor.cursor);
            if (rc == KRB5_KT_END) {
                break;
            }
            if (rc) {
                return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", context);
            }
            entries.list.push_back(entry);
        }
    }
    std::string copy_name = krb5_module_keytab_name();
    krb5_keytab mem = nullptr;
    krb5_error_code rc = krb5_kt_resolve(ctx, copy_name.c_str(), &mem);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", context);
    }
    for (auto i = entries.list.rbegin(), e = entries.list.rend(); i != e; ++i) {
        rc = krb5_kt_add_entry(ctx, mem, &*i);
        if (rc) {
            krb5_kt_close(ctx, mem);
            return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", context);
        }
    }
    keytab = mem;
    name = copy_name;
    return 0;
}

static bool krb5_network_sandbox_allows_unmanaged_library_io(ExceptionSink* xsink, const char* context) {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return true;
    }

    ReferenceHolder<QoreHashNode> config(smh->network().getConfiguration(xsink), xsink);
    if (*xsink) {
        return false;
    }

    QoreValue policy = config->getKeyValue("default_policy");
    bool default_allow = false;
    if (policy.getType() == NT_STRING) {
        QoreStringValueHelper policy_str(policy);
        default_allow = !strcmp(policy_str->c_str(), "allow");
    }
    const QoreListNode* allowed_hosts = config->getKeyValue("allowed_hosts").get<const QoreListNode>();
    const QoreListNode* allowed_ports = config->getKeyValue("allowed_ports").get<const QoreListNode>();
    bool unrestricted = default_allow
        && (!allowed_hosts || allowed_hosts->empty())
        && (!allowed_ports || allowed_ports->empty())
        && !config->getKeyValue("allowed_ranges_count").getAsBigInt()
        && !config->getKeyValue("denied_ranges_count").getAsBigInt();

    if (unrestricted) {
        return true;
    }

    xsink->raiseException("KRB5-SANDBOX-ERROR",
        "%s: MIT Kerberos/GSSAPI performs KDC network I/O internally, so this module cannot enforce "
        "the active fine-grained network sandbox policy with post-DNS checks", context);
    return false;
}

//! Gives the directory of the replay caches of the GSSAPI acceptors of code that a sandbox governs (qore#7756)
/** The temporary directory of the process (\c TMPDIR, \c TMP, \c TEMP, \c TEMPDIR or \c /tmp, as
    \c Util::tmp_location() finds it) and in it a directory of the module for the effective user of the process
*/
static std::string krb5_rcache_dir() {
    std::string dir;
    for (const char* var : {"TMPDIR", "TMP", "TEMP", "TEMPDIR"}) {
        QoreEnvironmentValue val(var);
        if (val && !val.str().empty()) {
            dir = val.str();
            break;
        }
    }
    if (dir.empty()) {
        dir = "/tmp";
    }
    char* real = realpath(dir.c_str(), nullptr);
    if (real) {
        dir = real;
        free(real);
    }
    while (dir.size() > 1 && dir.back() == '/') {
        dir.pop_back();
    }
    if (dir.back() != '/') {
        dir += '/';
    }
    dir += "qore-krb5-rcache-" + std::to_string(geteuid());
    return dir;
}

//! Checks the replay cache directory and, if it exists, the replay cache file of a GSSAPI acceptor of code that a
//! sandbox governs (qore#7756)
/** The library opens the replay cache by name, following links, for every authenticator that it accepts: the
    directory must be a directory of the effective user that only it can use, in a temporary directory that other
    users cannot change entries of (sticky, or not writable by them), and the file a regular file of the effective
    user with one link, or the library could write to another file; and the filesystem policy of the caller's sandbox
    must not allow it to change the entries on that path (the temporary directory, the replay cache directory or the
    file), as it could replace the directory or the file between this check and the library's open, which is not
    detected.  The sandboxes of other code that may change them are not known here: no sandbox may be given that
    access.

    @return 0 for OK, -1 if an exception was raised
*/
static int krb5_check_rcache(const std::string& dir, const std::string& path, ExceptionSink* xsink,
        const char* context) {
    std::string tmp = dir.substr(0, dir.rfind('/'));
    if (tmp.empty()) {
        tmp = "/";
    }
    struct stat st;
    if (stat(tmp.c_str(), &st) || !S_ISDIR(st.st_mode) || ((st.st_mode & (S_IWGRP | S_IWOTH))
        && !(st.st_mode & S_ISVTX))) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the temporary directory '%s' of the replay caches of the "
            "GSSAPI acceptors of code that a sandbox governs is writable by other users and not sticky", context,
            tmp.c_str());
        return -1;
    }
    // the owner of a directory can rename and remove the entries of others in it, also with the sticky bit
    if (st.st_uid && st.st_uid != geteuid()) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the temporary directory '%s' of the replay caches of the "
            "GSSAPI acceptors of code that a sandbox governs belongs to another user than root or the effective user "
            "of the process", context, tmp.c_str());
        return -1;
    }
    if (lstat(dir.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077)) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the replay cache directory '%s' of the GSSAPI acceptors of "
            "code that a sandbox governs is not a directory that only the effective user of the process can use",
            context, dir.c_str());
        return -1;
    }
    if (lstat(path.c_str(), &st) ? errno != ENOENT
        : (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid())) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the replay cache '%s' of the GSSAPI acceptor of code that a "
            "sandbox governs is not a regular file of the effective user of the process with one link", context,
            path.c_str());
        return -1;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh) {
        for (const char* p : {tmp.c_str(), dir.c_str(), path.c_str()}) {
            for (int mode : {QSEC_WRITE, QSEC_CREATE, QSEC_DELETE}) {
                // a query of the policy: a denial is the expected answer
                ExceptionSink probe_xsink;
                QoreAccessProbe probe(probe_xsink);
                bool allowed = smh->checkFilesystemAccess(p, mode, &probe_xsink);
                probe_xsink.clear();
                if (allowed) {
                    xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the filesystem policy of the sandbox allows "
                        "changes to '%s' on the path of the replay cache of its GSSAPI acceptors, with which it could "
                        "make the library write to other files; no sandbox may be given write, create or delete "
                        "access to the temporary directory or to the replay cache directory", context, p);
                    return -1;
                }
            }
        }
    }
    return 0;
}

//! The token of a process (see krb5_process_token())
struct Krb5ProcessToken {
    //! the process that the token was made for
    pid_t pid;
    //! the token
    std::string token;
};

//! the token of the process, if one was made
static std::atomic<Krb5ProcessToken*> krb5_current_process_token(nullptr);

//! the fork handler of the token (see qore/QoreForkHandler.h)
static QoreForkHandlerRegistration* krb5_process_token_fork_reg = nullptr;

//! gives up the token of the parent in a child process created with fork()
static void krb5_process_token_fork_child(void*) {
    krb5_current_process_token.store(nullptr, std::memory_order_release);
}

//! Gives a token of the process, which makes names of the module that are unique only in the process unique on the
//! host; a new one after a fork
/** Lock-free, so that a fork while another thread makes a token cannot leave a lock held in the child: a token is an
    immutable object that an atomic pointer publishes; a caller that finds none, or one of another process, makes one
    and publishes it unless another thread was faster.  The child fork handler of the module gives up the token of the
    parent, as a child in a PID namespace of its own can have the process ID of its parent; the process ID is compared
    for a child that was made without the fork handlers.  The object that a token of the process replaces after a fork
    is not freed (once per fork; a handler frees no memory).

    @return 0 for OK, -1 if an exception was raised
*/
static int krb5_process_token(std::string& out, ExceptionSink* xsink) {
    pid_t pid = getpid();
    Krb5ProcessToken* t = krb5_current_process_token.load(std::memory_order_acquire);
    while (!t || t->pid != pid) {
        Krb5ProcessToken* nt;
        try {
            std::random_device rd;
            std::string rv = std::to_string(pid) + '-';
            krb5_append_hex(rv, std::to_string(rd()) + '-' + std::to_string(rd()));
            nt = new Krb5ProcessToken{pid, rv};
        } catch (const std::exception&) {
            xsink->raiseException("KRB5-SANDBOX-ERROR", "importing GSSAPI credential from keytab: no random source "
                "is available for the name of the replay cache of a GSSAPI acceptor of code that a sandbox governs");
            return -1;
        }
        if (krb5_current_process_token.compare_exchange_strong(t, nt, std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            t = nt;
        } else {
            // another thread published one first: t is it
            delete nt;
        }
    }
    out = t->token;
    return 0;
}

//! Gives the replay cache of the GSSAPI acceptor credentials of the caller's isolation domain (qore#7756)
/** The acceptor writes every authenticator that it accepts to the replay cache; without one in the credential, the
    library uses the replay cache of the process (the default replay cache file in the system's temporary directory,
    or the one of \c KRB5RCACHENAME, \c KRB5RCACHETYPE and \c KRB5RCACHEDIR), which is shared with the rest of the
    process and with other isolation domains.

    The replay cache of the domain is module state, as the memory credential caches of the domain are, not a file of
    the sandbox: a \c file2 replay cache in a directory of the module in the temporary directory of the process
    (see krb5_rcache_dir()), created with mode 0700, named with the prefix of the domain (and, for the namespace of a
    Program, a token of the process); no filesystem access is needed or checked for it, and no sandbox may be given
    access to the directory.  The file is created here if it does not exist (never through a link).  A temporary
    directory of the caller's Program (qore#7656) can replace that of the process, if no sandbox can access it.

    @return 0 for OK, -1 if an exception was raised
*/
static int krb5_sandbox_rcache_name(const Krb5CacheNamespace& ns, std::string& dir, std::string& rcache_path,
        ExceptionSink* xsink) {
    const char* context = "importing GSSAPI credential from keytab";
    dir = krb5_rcache_dir();
    if (mkdir(dir.c_str(), 0700) && errno != EEXIST) {
        xsink->raiseErrnoException("KRB5-SANDBOX-ERROR", errno, "%s: cannot create the replay cache directory '%s' "
            "of the GSSAPI acceptors of code that a sandbox governs", context, dir.c_str());
        return -1;
    }
    std::string name = ns.prefix;
    if (ns.by_program) {
        // Program IDs are unique only in the process
        std::string token;
        if (krb5_process_token(token, xsink)) {
            return -1;
        }
        name += token + '-';
    }
    name += "krb5-rcache";
    if (name.size() > NAME_MAX) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the isolation domain name is too long for the name of the "
            "replay cache of its GSSAPI acceptors", context);
        return -1;
    }
    std::string path = dir + '/' + name;
    if (krb5_check_rcache(dir, path, xsink, context)) {
        return -1;
    }
    // created as a new file of the effective user, never through a link; an existing one was checked above
    int fd = q_move_from_standard_descriptor(open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (fd < 0) {
        xsink->raiseErrnoException("KRB5-SANDBOX-ERROR", errno, "%s: cannot create the replay cache '%s' of the "
            "GSSAPI acceptor of code that a sandbox governs", context, path.c_str());
        return -1;
    }
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid();
    close(fd);
    if (!ok) {
        xsink->raiseException("KRB5-SANDBOX-ERROR", "%s: the replay cache '%s' of the GSSAPI acceptor of code that a "
            "sandbox governs is not a regular file of the effective user of the process with one link", context,
            path.c_str());
        return -1;
    }
    rcache_path = path;
    return 0;
}

DLLLOCAL QoreStringNode* krb5_unparse_principal(krb5_context ctx, krb5_const_principal principal, ExceptionSink* xsink,
        const char* err, const char* context) {
    char* name = nullptr;
    krb5_error_code rc = krb5_unparse_name(ctx, principal, &name);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, err, context);
        return nullptr;
    }

    QoreStringNode* rv = new QoreStringNode(name);
    krb5_free_unparsed_name(ctx, name);
    return rv;
}

QoreKrb5Principal::QoreKrb5Principal(const char* p, ExceptionSink* xsink) : QoreKrb5Principal(p, 0, xsink) {
}

QoreKrb5Principal::QoreKrb5Principal(const char* p, krb5_flags parse_flags, ExceptionSink* xsink) {
    if (!p || !*p) {
        xsink->raiseException("KRB5-PRINCIPAL-ERROR", "principal string cannot be empty");
        return;
    }

    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    rc = parse_flags ? krb5_parse_name_flags(ctx, p, parse_flags, &principal) : krb5_parse_name(ctx, p, &principal);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-PRINCIPAL-ERROR", "parsing kerberos principal");
        return;
    }
}

QoreKrb5Principal::QoreKrb5Principal(krb5_context source_ctx, krb5_principal source_principal, ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    rc = krb5_copy_principal(source_ctx, source_principal, &principal);
    if (rc) {
        krb5_raise_exception(xsink, source_ctx, rc, "KRB5-PRINCIPAL-ERROR", "copying kerberos principal");
    }
}

QoreKrb5Principal::QoreKrb5Principal(const QoreKrb5Principal& other, ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }
    rc = krb5_copy_principal(other.ctx, other.principal, &principal);
    if (rc) {
        krb5_raise_exception(xsink, other.ctx, rc, "KRB5-PRINCIPAL-ERROR", "copying kerberos principal");
    }
}

QoreKrb5Principal::~QoreKrb5Principal() {
    if (principal) {
        krb5_free_principal(ctx, principal);
    }
    if (ctx) {
        krb5_free_context(ctx);
    }
}

QoreStringNode* QoreKrb5Principal::toString(ExceptionSink* xsink) const {
    return krb5_unparse_principal(ctx, principal, xsink, "KRB5-PRINCIPAL-ERROR",
        "unparsing kerberos principal");
}

QoreStringNode* QoreKrb5Principal::getRealm(ExceptionSink* xsink) const {
    const krb5_data* realm = krb5_princ_realm(ctx, principal);
    if (!realm || !realm->data) {
        xsink->raiseException("KRB5-REALM-ERROR", "kerberos principal does not have a realm");
        return nullptr;
    }
    return new QoreStringNode(realm->data, realm->length);
}

int QoreKrb5Principal::getComponentCount() const {
    return krb5_princ_size(ctx, principal);
}

QoreStringNode* QoreKrb5Principal::getComponent(int idx, ExceptionSink* xsink) const {
    if (idx < 0 || idx >= krb5_princ_size(ctx, principal)) {
        xsink->raiseException("KRB5-PRINCIPAL-ERROR", "principal component index %d out of range", idx);
        return nullptr;
    }
    const krb5_data* data = krb5_princ_component(ctx, principal, idx);
    return new QoreStringNode(data->data, data->length);
}

bool QoreKrb5Principal::equals(const QoreKrb5Principal& other) const {
    return krb5_principal_compare(ctx, principal, other.principal);
}

class QoreGssChannelBindingOptions {
public:
    OM_uint32 initiator_addrtype = GSS_C_AF_NULLADDR;
    OM_uint32 acceptor_addrtype = GSS_C_AF_NULLADDR;
    std::vector<unsigned char> initiator_address;
    std::vector<unsigned char> acceptor_address;
    std::vector<unsigned char> application_data;
    bool has_channel_bindings = false;

protected:
    DLLLOCAL void parseChannelBindingOptions(const QoreHashNode* opts, ExceptionSink* xsink) {
        parseAddrType(opts, "channel_binding_initiator_addrtype", initiator_addrtype, xsink);
        if (*xsink) {
            return;
        }
        parseAddrType(opts, "channel_binding_acceptor_addrtype", acceptor_addrtype, xsink);
        if (*xsink) {
            return;
        }
        parseHexOption(opts, "channel_binding_initiator_address_hex", initiator_address, xsink);
        if (*xsink) {
            return;
        }
        parseHexOption(opts, "channel_binding_acceptor_address_hex", acceptor_address, xsink);
        if (*xsink) {
            return;
        }
        parseHexOption(opts, "channel_binding_application_data_hex", application_data, xsink);
        if (*xsink) {
            return;
        }
        has_channel_bindings = !initiator_address.empty() || !acceptor_address.empty() || !application_data.empty();
        if (!has_channel_bindings) {
            if (initiator_addrtype != GSS_C_AF_NULLADDR || acceptor_addrtype != GSS_C_AF_NULLADDR) {
                xsink->raiseException("KRB5-GSS-ARG-ERROR", "channel-binding address types require address data");
            }
            return;
        }
        if ((initiator_addrtype == GSS_C_AF_NULLADDR) != initiator_address.empty()) {
            xsink->raiseException("KRB5-GSS-ARG-ERROR",
                "channel-binding initiator address requires a non-null address type and address data");
            return;
        }
        if ((acceptor_addrtype == GSS_C_AF_NULLADDR) != acceptor_address.empty()) {
            xsink->raiseException("KRB5-GSS-ARG-ERROR",
                "channel-binding acceptor address requires a non-null address type and address data");
        }
    }

private:
    DLLLOCAL static void parseAddrType(const QoreHashNode* opts, const char* key, OM_uint32& value,
            ExceptionSink* xsink) {
        QoreValue v = opts->getKeyValue(key);
        if (v.isNullOrNothing()) {
            return;
        }
        int64 i = v.getAsBigInt();
        if (i < 0 || i > UINT32_MAX) {
            xsink->raiseException("KRB5-GSS-ARG-ERROR", "option '%s' must be between 0 and %u", key, UINT32_MAX);
            return;
        }
        value = static_cast<OM_uint32>(i);
    }

    DLLLOCAL static void parseHexOption(const QoreHashNode* opts, const char* key, std::vector<unsigned char>& value,
            ExceptionSink* xsink) {
        QoreValue v = opts->getKeyValue(key);
        if (v.isNullOrNothing()) {
            return;
        }

        QoreStringValueHelper str(v, QCS_UTF8, xsink);
        if (*xsink) {
            return;
        }
        if (!str->c_str() || !*str->c_str()) {
            xsink->raiseException("KRB5-GSS-ARG-ERROR", "option '%s' cannot be empty", key);
            return;
        }
        QoreStringMaker what("option '%s'", key);
        if (krb5_check_no_nul(*str, what.c_str(), "hex strings", "KRB5-GSS-ARG-ERROR", true, xsink)) {
            return;
        }
        decode_hex(str->c_str(), value, xsink, "KRB5-GSS-ARG-ERROR", key);
    }
};

class QoreGssClientContextOptions : public QoreGssChannelBindingOptions {
public:
    OM_uint32 req_flags = GSS_C_MUTUAL_FLAG | GSS_C_SEQUENCE_FLAG | GSS_C_INTEG_FLAG;
    OM_uint32 lifetime_req = 0;
    gss_OID mech = gss_mech_krb5;
    gss_OID name_type = GSS_KRB5_NT_PRINCIPAL_NAME;

    DLLLOCAL QoreGssClientContextOptions(const QoreHashNode* opts, ExceptionSink* xsink) {
        if (!opts) {
            return;
        }

        QoreValue v = opts->getKeyValue("flags");
        if (!v.isNullOrNothing()) {
            int64 flags = v.getAsBigInt();
            if (flags < 0 || flags > UINT32_MAX) {
                xsink->raiseException("KRB5-GSS-ARG-ERROR", "option 'flags' must be between 0 and %u", UINT32_MAX);
                return;
            }
            req_flags = static_cast<OM_uint32>(flags);
        }

        v = opts->getKeyValue("lifetime");
        if (!v.isNullOrNothing()) {
            int64 lifetime = v.getAsBigInt();
            if (lifetime < 0 || lifetime > UINT32_MAX) {
                xsink->raiseException("KRB5-GSS-ARG-ERROR", "option 'lifetime' must be between 0 and %u",
                    UINT32_MAX);
                return;
            }
            lifetime_req = static_cast<OM_uint32>(lifetime);
        }

        v = opts->getKeyValue("mechanism");
        if (!v.isNullOrNothing()) {
            QoreStringValueHelper mechanism(v, QCS_UTF8, xsink);
            if (*xsink) {
                return;
            }
            if (!mechanism->c_str() || !*mechanism->c_str()) {
                xsink->raiseException("KRB5-GSS-ARG-ERROR", "option 'mechanism' cannot be empty");
                return;
            }
            // the mechanism is compared as a C string, which would be cut at a NUL character
            if (krb5_check_no_nul(*mechanism, "GSSAPI mechanism", "GSSAPI mechanisms", "KRB5-GSS-ARG-ERROR", false,
                    xsink)) {
                return;
            }
            if (!qore_ascii_strcasecmp(mechanism->c_str(), "kerberos")) {
                mech = gss_mech_krb5;
            } else if (!qore_ascii_strcasecmp(mechanism->c_str(), "default")) {
                mech = GSS_C_NO_OID;
            } else {
                xsink->raiseException("KRB5-GSS-ARG-ERROR",
                    "unsupported GSSAPI mechanism '%s'; supported values are 'kerberos' and 'default'",
                    mechanism->c_str());
                return;
            }
        }

        v = opts->getKeyValue("name_type");
        if (!v.isNullOrNothing()) {
            QoreStringValueHelper nt(v, QCS_UTF8, xsink);
            if (*xsink) {
                return;
            }
            if (!nt->c_str() || !*nt->c_str()) {
                xsink->raiseException("KRB5-GSS-ARG-ERROR", "option 'name_type' cannot be empty");
                return;
            }
            // the name type is compared as a C string, which would be cut at a NUL character
            if (krb5_check_no_nul(*nt, "GSSAPI name type", "GSSAPI name types", "KRB5-GSS-ARG-ERROR", false, xsink)) {
                return;
            }
            if (!qore_ascii_strcasecmp(nt->c_str(), "krb5-principal")) {
                name_type = GSS_KRB5_NT_PRINCIPAL_NAME;
            } else if (!qore_ascii_strcasecmp(nt->c_str(), "hostbased-service")) {
                name_type = GSS_C_NT_HOSTBASED_SERVICE;
            } else if (!qore_ascii_strcasecmp(nt->c_str(), "default")) {
                name_type = GSS_C_NO_OID;
            } else {
                xsink->raiseException("KRB5-GSS-ARG-ERROR",
                    "unsupported GSSAPI name type '%s'; supported values are 'krb5-principal', "
                    "'hostbased-service', and 'default'", nt->c_str());
                return;
            }
        }

        parseChannelBindingOptions(opts, xsink);
    }
};

QoreGssClientContext::QoreGssClientContext(const char* service_principal, const QoreHashNode* opts,
        ExceptionSink* xsink) : QoreGssClientContext(service_principal, nullptr, opts, xsink) {
}

QoreGssClientContext::QoreGssClientContext(const char* service_principal, QoreGssCredential* cred,
        const QoreHashNode* opts, ExceptionSink* xsink) {
    if (!service_principal || !*service_principal) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "service principal cannot be empty");
        return;
    }

    QoreGssClientContextOptions parsed_opts(opts, xsink);
    if (*xsink) {
        return;
    }
    req_flags = parsed_opts.req_flags;
    lifetime_req = parsed_opts.lifetime_req;
    mech = parsed_opts.mech;
    name_type = parsed_opts.name_type;
    memset(&channel_bindings, 0, sizeof(channel_bindings));
    if (parsed_opts.has_channel_bindings) {
        has_channel_bindings = true;
        channel_binding_initiator_address = parsed_opts.initiator_address;
        channel_binding_acceptor_address = parsed_opts.acceptor_address;
        channel_binding_application_data = parsed_opts.application_data;
        channel_bindings.initiator_addrtype = parsed_opts.initiator_addrtype;
        channel_bindings.acceptor_addrtype = parsed_opts.acceptor_addrtype;
        channel_bindings.initiator_address.length = channel_binding_initiator_address.size();
        channel_bindings.initiator_address.value = channel_binding_initiator_address.empty()
            ? nullptr : channel_binding_initiator_address.data();
        channel_bindings.acceptor_address.length = channel_binding_acceptor_address.size();
        channel_bindings.acceptor_address.value = channel_binding_acceptor_address.empty()
            ? nullptr : channel_binding_acceptor_address.data();
        channel_bindings.application_data.length = channel_binding_application_data.size();
        channel_bindings.application_data.value = channel_binding_application_data.empty()
            ? nullptr : channel_binding_application_data.data();
    }

    OM_uint32 min_stat = 0;
    gss_buffer_desc namebuf;
    namebuf.length = strlen(service_principal);
    namebuf.value = const_cast<char*>(service_principal);
    OM_uint32 maj = gss_import_name(&min_stat, &namebuf, name_type, &target_name);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "importing GSSAPI target name");
        return;
    }

    target_display = service_principal;

    if (cred) {
        cred->ref();
        cred_ref = cred;
    }
}

QoreGssClientContext::~QoreGssClientContext() {
    reset();
    if (target_name != GSS_C_NO_NAME) {
        OM_uint32 min_stat = 0;
        gss_release_name(&min_stat, &target_name);
    }
    if (cred_ref) {
        cred_ref->deref();
        cred_ref = nullptr;
    }
}

QoreStringNode* QoreGssClientContext::getTargetName() const {
    return new QoreStringNode(target_display.c_str());
}

bool QoreGssClientContext::isComplete() const {
    return complete;
}

void QoreGssClientContext::reset() {
    if (ctx != GSS_C_NO_CONTEXT) {
        OM_uint32 min_stat = 0;
        gss_delete_sec_context(&min_stat, &ctx, GSS_C_NO_BUFFER);
        ctx = GSS_C_NO_CONTEXT;
    }
    complete = false;
}

QoreHashNode* QoreGssClientContext::step(const char* token_hex, ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "gssapi context initialization")) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink, "initializing GSSAPI security context")) {
        return nullptr;
    }
    // the default credentials are those of the default cache of the process, which is not visible to code that a
    // sandbox governs (qore#7671): it gives a credential of a cache of its own
    if (!cred_ref) {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh) {
            xsink->raiseException("KRB5-SANDBOX-ERROR", "initializing GSSAPI security context: the default credentials "
                "of the process are not visible to code that a sandbox governs; give a credential of a cache of its "
                "own (GssCredential::fromCredentialCache())");
            return nullptr;
        }
    }

    gss_buffer_desc input_token = GSS_C_EMPTY_BUFFER;
    std::vector<unsigned char> input_bytes;
    if (token_hex && *token_hex) {
        if (!decode_hex(token_hex, input_bytes, xsink, "decoding GSSAPI input token")) {
            return nullptr;
        }
        input_token.value = input_bytes.data();
        input_token.length = input_bytes.size();
    }

    OM_uint32 actual_flags = 0;
    OM_uint32 lifetime = 0;
    GssBufferHolder output_token;
    OM_uint32 min_stat = 0;
    // the process's default credential is the host's (qore#6844)
    if (!cred_ref && !krb5_check_host_credential(xsink, "KRB5-GSS-ERROR",
            "initializing a GSSAPI security context with the default credential")) {
        return nullptr;
    }
    OM_uint32 maj = gss_init_sec_context(&min_stat, cred_ref ? cred_ref->cred : GSS_C_NO_CREDENTIAL, &ctx,
        target_name, mech, req_flags, lifetime_req, has_channel_bindings ? &channel_bindings : GSS_C_NO_CHANNEL_BINDINGS,
        input_token.length ? &input_token : GSS_C_NO_BUFFER, nullptr, &output_token.buf, &actual_flags, &lifetime);

    if (maj != GSS_S_COMPLETE && maj != GSS_S_CONTINUE_NEEDED) {
        reset();
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "initializing GSSAPI security context");
        return nullptr;
    }

    complete = maj == GSS_S_COMPLETE;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssStepInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("complete", complete, xsink);
    rv->setKeyValue("flags", (int64)actual_flags, xsink);
    rv->setKeyValue("lifetime", (int64)lifetime, xsink);
    if (output_token.buf.length) {
        ReferenceHolder<QoreStringNode> token(
            encode_hex(static_cast<const unsigned char*>(output_token.buf.value), output_token.buf.length, xsink,
                "encoding GSSAPI output token"), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue("token", token.release(), xsink);
    } else {
        rv->setKeyValue("token", QoreValue(), xsink);
    }
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssClientContext::wrap(const char* message_hex, bool confidential, int qop, ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI wrap message")) {
        return nullptr;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi message wrapping")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = message_bytes.empty() ? nullptr : message_bytes.data();
    input.length = message_bytes.size();

    int conf_state = 0;
    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_wrap(&min_stat, ctx, confidential ? 1 : 0, static_cast<gss_qop_t>(qop), &input, &conf_state,
        &output.buf);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "wrapping GSSAPI message");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssWrapInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> token(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI wrapped token"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("token", token.release(), xsink);
    rv->setKeyValue("confidential", conf_state ? true : false, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssClientContext::unwrap(const char* token_hex, ExceptionSink* xsink) {
    std::vector<unsigned char> token_bytes;
    if (!decode_hex(token_hex, token_bytes, xsink, "decoding GSSAPI wrapped token")) {
        return nullptr;
    }
    if (token_bytes.empty()) {
        xsink->raiseException("KRB5-TOKEN-ERROR", "decoding GSSAPI wrapped token: token cannot be empty");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi message unwrapping")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = token_bytes.data();
    input.length = token_bytes.size();

    int conf_state = 0;
    gss_qop_t qop_state = 0;
    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_unwrap(&min_stat, ctx, &input, &output.buf, &conf_state, &qop_state);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "unwrapping GSSAPI message");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssUnwrapInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> message(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI unwrapped message"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("message", message.release(), xsink);
    rv->setKeyValue("confidential", conf_state ? true : false, xsink);
    rv->setKeyValue("qop", (int64)qop_state, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssClientContext::getMic(const char* message_hex, int qop, ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI getMic message")) {
        return nullptr;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi getMic")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = message_bytes.empty() ? nullptr : message_bytes.data();
    input.length = message_bytes.size();

    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_get_mic(&min_stat, ctx, static_cast<gss_qop_t>(qop), &input, &output.buf);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "computing GSSAPI MIC");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssMicInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> token(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI MIC token"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("token", token.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssClientContext::verifyMic(const char* message_hex, const char* mic_hex, ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI verifyMic message")) {
        return nullptr;
    }
    std::vector<unsigned char> mic_bytes;
    if (!decode_hex(mic_hex, mic_bytes, xsink, "decoding GSSAPI verifyMic MIC token")) {
        return nullptr;
    }
    if (mic_bytes.empty()) {
        xsink->raiseException("KRB5-TOKEN-ERROR", "decoding GSSAPI verifyMic MIC token: token cannot be empty");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi verifyMic")) {
        return nullptr;
    }

    gss_buffer_desc message = GSS_C_EMPTY_BUFFER;
    message.value = message_bytes.empty() ? nullptr : message_bytes.data();
    message.length = message_bytes.size();

    gss_buffer_desc mic = GSS_C_EMPTY_BUFFER;
    mic.value = mic_bytes.data();
    mic.length = mic_bytes.size();

    gss_qop_t qop_state = 0;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_verify_mic(&min_stat, ctx, &message, &mic, &qop_state);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "verifying GSSAPI MIC");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssMicVerifyInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("qop", (int64)qop_state, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

int64 QoreGssClientContext::getWrapSizeLimit(int64 output_size, bool confidential, int qop, ExceptionSink* xsink) {
    if (output_size < 0 || output_size > UINT32_MAX) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "output size must be between 0 and %u bytes", UINT32_MAX);
        return 0;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return 0;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return 0;
    }
    if (qore_check_cancel(xsink, "checking GSSAPI wrap size limit")) {
        return 0;
    }

    OM_uint32 max_input_size = 0;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_wrap_size_limit(&min_stat, ctx, confidential ? 1 : 0, static_cast<gss_qop_t>(qop),
        static_cast<OM_uint32>(output_size), &max_input_size);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "checking GSSAPI wrap size limit");
        return 0;
    }
    return max_input_size;
}

class QoreGssAcceptorContextOptions : public QoreGssChannelBindingOptions {
public:
    DLLLOCAL QoreGssAcceptorContextOptions(const QoreHashNode* opts, ExceptionSink* xsink) {
        if (!opts) {
            return;
        }
        parseChannelBindingOptions(opts, xsink);
    }
};

QoreGssAcceptorContext::QoreGssAcceptorContext(const QoreHashNode* opts, ExceptionSink* xsink)
        : QoreGssAcceptorContext(nullptr, opts, xsink) {
}

QoreGssAcceptorContext::QoreGssAcceptorContext(QoreGssCredential* cred, const QoreHashNode* opts,
        ExceptionSink* xsink) {
    QoreGssAcceptorContextOptions parsed_opts(opts, xsink);
    if (*xsink) {
        return;
    }

    memset(&channel_bindings, 0, sizeof(channel_bindings));
    if (parsed_opts.has_channel_bindings) {
        has_channel_bindings = true;
        channel_binding_initiator_address = parsed_opts.initiator_address;
        channel_binding_acceptor_address = parsed_opts.acceptor_address;
        channel_binding_application_data = parsed_opts.application_data;
        channel_bindings.initiator_addrtype = parsed_opts.initiator_addrtype;
        channel_bindings.acceptor_addrtype = parsed_opts.acceptor_addrtype;
        channel_bindings.initiator_address.length = channel_binding_initiator_address.size();
        channel_bindings.initiator_address.value = channel_binding_initiator_address.empty()
            ? nullptr : channel_binding_initiator_address.data();
        channel_bindings.acceptor_address.length = channel_binding_acceptor_address.size();
        channel_bindings.acceptor_address.value = channel_binding_acceptor_address.empty()
            ? nullptr : channel_binding_acceptor_address.data();
        channel_bindings.application_data.length = channel_binding_application_data.size();
        channel_bindings.application_data.value = channel_binding_application_data.empty()
            ? nullptr : channel_binding_application_data.data();
    }

    if (cred) {
        cred->ref();
        cred_ref = cred;
    }
}

QoreGssAcceptorContext::~QoreGssAcceptorContext() {
    reset();
    if (cred_ref) {
        cred_ref->deref();
        cred_ref = nullptr;
    }
}

QoreStringNode* QoreGssAcceptorContext::getInitiatorName() const {
    return initiator_display.empty() ? nullptr : new QoreStringNode(initiator_display.c_str());
}

bool QoreGssAcceptorContext::isComplete() const {
    return complete;
}

void QoreGssAcceptorContext::reset() {
    if (ctx != GSS_C_NO_CONTEXT) {
        OM_uint32 min_stat = 0;
        gss_delete_sec_context(&min_stat, &ctx, GSS_C_NO_BUFFER);
        ctx = GSS_C_NO_CONTEXT;
    }
    if (initiator_name != GSS_C_NO_NAME) {
        OM_uint32 min_stat = 0;
        gss_release_name(&min_stat, &initiator_name);
        initiator_name = GSS_C_NO_NAME;
    }
    if (delegated_cred != GSS_C_NO_CREDENTIAL) {
        OM_uint32 min_stat = 0;
        gss_release_cred(&min_stat, &delegated_cred);
        delegated_cred = GSS_C_NO_CREDENTIAL;
    }
    initiator_display.clear();
    complete = false;
}

QoreHashNode* QoreGssAcceptorContext::step(const char* token_hex, ExceptionSink* xsink) {
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh) {
            // without a credential, the acceptor uses the default keytab of the process, which is not visible to code
            // that a sandbox governs (qore#7736): it gives a credential of a keytab of its own
            if (!cred_ref) {
                xsink->raiseException("KRB5-SANDBOX-ERROR", "accepting GSSAPI security context: the default keytab of "
                    "the process is not visible to code that a sandbox governs; give a credential of a keytab of its "
                    "own (GssCredential::fromKeytab())");
                return nullptr;
            }
            // the acceptor writes the authenticators that it accepts to the replay cache of its credential: that of
            // the isolation domain whose code acquired it from a keytab, which another domain does not use (a
            // credential that trusted code made and gave it uses the replay cache that trusted code chose) (qore#7756)
            if (!cred_ref->accept_prefix.empty()) {
                Krb5CacheNamespace ns;
                if (krb5_cache_namespace(ns, xsink, "accepting GSSAPI security context")) {
                    return nullptr;
                }
                if (cred_ref->accept_prefix != ns.prefix) {
                    xsink->raiseException("KRB5-SANDBOX-ERROR", "accepting GSSAPI security context: the credential "
                        "names the replay cache of another isolation domain than that of the code that a sandbox "
                        "governs; give a credential of a keytab of its own (GssCredential::fromKeytab())");
                    return nullptr;
                }
            }
        }
    }
    // the library opens the replay cache of the credential of sandboxed code by name, following links, for the
    // authenticator: it is checked before (qore#7756)
    if (cred_ref && !cred_ref->rcache_path.empty()
        && krb5_check_rcache(cred_ref->rcache_dir, cred_ref->rcache_path, xsink,
            "accepting GSSAPI security context")) {
        return nullptr;
    }
    if (!token_hex || !*token_hex) {
        xsink->raiseException("KRB5-TOKEN-ERROR", "GSSAPI acceptor input token cannot be empty");
        return nullptr;
    }

    std::vector<unsigned char> input_bytes;
    if (!decode_hex(token_hex, input_bytes, xsink, "decoding GSSAPI acceptor input token")) {
        return nullptr;
    }
    if (input_bytes.empty()) {
        xsink->raiseException("KRB5-TOKEN-ERROR", "decoding GSSAPI acceptor input token: token cannot be empty");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi context acceptance")) {
        return nullptr;
    }

    gss_buffer_desc input_token = GSS_C_EMPTY_BUFFER;
    input_token.value = input_bytes.data();
    input_token.length = input_bytes.size();

    gss_name_t src_name = GSS_C_NO_NAME;
    gss_OID mech_type = GSS_C_NO_OID;
    OM_uint32 actual_flags = 0;
    OM_uint32 lifetime = 0;
    GssBufferHolder output_token;
    OM_uint32 min_stat = 0;
    // the default acceptor credential (the host's keytab) is the host's (qore#6844)
    if (!cred_ref && !krb5_check_host_credential(xsink, "KRB5-GSS-ERROR",
            "accepting a GSSAPI security context with the default acceptor credential")) {
        return nullptr;
    }
    OM_uint32 maj = gss_accept_sec_context(&min_stat, &ctx, cred_ref ? cred_ref->cred : GSS_C_NO_CREDENTIAL,
        &input_token, has_channel_bindings ? &channel_bindings : GSS_C_NO_CHANNEL_BINDINGS, &src_name,
        &mech_type, &output_token.buf, &actual_flags, &lifetime, &delegated_cred);

    if (maj != GSS_S_COMPLETE && maj != GSS_S_CONTINUE_NEEDED) {
        reset();
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "accepting GSSAPI security context");
        return nullptr;
    }

    complete = maj == GSS_S_COMPLETE;

    if (src_name != GSS_C_NO_NAME) {
        GssBufferHolder display_name;
        maj = gss_display_name(&min_stat, src_name, &display_name.buf, nullptr);
        if (maj != GSS_S_COMPLETE) {
            gss_release_name(&min_stat, &src_name);
            reset();
            gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "displaying GSSAPI initiator name");
            return nullptr;
        }

        if (initiator_name != GSS_C_NO_NAME) {
            gss_release_name(&min_stat, &initiator_name);
        }
        initiator_name = src_name;
        initiator_display.assign(static_cast<const char*>(display_name.buf.value), display_name.buf.length);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssStepInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("complete", complete, xsink);
    rv->setKeyValue("flags", (int64)actual_flags, xsink);
    rv->setKeyValue("lifetime", (int64)lifetime, xsink);
    if (output_token.buf.length) {
        ReferenceHolder<QoreStringNode> token(
            encode_hex(static_cast<const unsigned char*>(output_token.buf.value), output_token.buf.length, xsink,
                "encoding GSSAPI acceptor output token"), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue("token", token.release(), xsink);
    } else {
        rv->setKeyValue("token", QoreValue(), xsink);
    }
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssAcceptorContext::wrap(const char* message_hex, bool confidential, int qop,
        ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI acceptor wrap message")) {
        return nullptr;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi acceptor message wrapping")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = message_bytes.empty() ? nullptr : message_bytes.data();
    input.length = message_bytes.size();

    int conf_state = 0;
    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_wrap(&min_stat, ctx, confidential ? 1 : 0, static_cast<gss_qop_t>(qop), &input, &conf_state,
        &output.buf);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "wrapping GSSAPI acceptor message");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssWrapInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> token(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI acceptor wrapped token"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("token", token.release(), xsink);
    rv->setKeyValue("confidential", conf_state ? true : false, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssAcceptorContext::unwrap(const char* token_hex, ExceptionSink* xsink) {
    std::vector<unsigned char> token_bytes;
    if (!decode_hex(token_hex, token_bytes, xsink, "decoding GSSAPI acceptor wrapped token")) {
        return nullptr;
    }
    if (token_bytes.empty()) {
        xsink->raiseException("KRB5-TOKEN-ERROR", "decoding GSSAPI acceptor wrapped token: token cannot be empty");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi acceptor message unwrapping")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = token_bytes.data();
    input.length = token_bytes.size();

    int conf_state = 0;
    gss_qop_t qop_state = 0;
    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_unwrap(&min_stat, ctx, &input, &output.buf, &conf_state, &qop_state);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "unwrapping GSSAPI acceptor message");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssUnwrapInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> message(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI acceptor unwrapped message"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("message", message.release(), xsink);
    rv->setKeyValue("confidential", conf_state ? true : false, xsink);
    rv->setKeyValue("qop", (int64)qop_state, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssAcceptorContext::getMic(const char* message_hex, int qop, ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI acceptor getMic message")) {
        return nullptr;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi acceptor getMic")) {
        return nullptr;
    }

    gss_buffer_desc input = GSS_C_EMPTY_BUFFER;
    input.value = message_bytes.empty() ? nullptr : message_bytes.data();
    input.length = message_bytes.size();

    GssBufferHolder output;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_get_mic(&min_stat, ctx, static_cast<gss_qop_t>(qop), &input, &output.buf);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "computing GSSAPI acceptor MIC");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssMicInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreStringNode> token(
        encode_hex(static_cast<const unsigned char*>(output.buf.value), output.buf.length, xsink,
            "encoding GSSAPI acceptor MIC token"), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("token", token.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreHashNode* QoreGssAcceptorContext::verifyMic(const char* message_hex, const char* mic_hex,
        ExceptionSink* xsink) {
    std::vector<unsigned char> message_bytes;
    if (!decode_hex(message_hex, message_bytes, xsink, "decoding GSSAPI acceptor verifyMic message")) {
        return nullptr;
    }
    std::vector<unsigned char> mic_bytes;
    if (!decode_hex(mic_hex, mic_bytes, xsink, "decoding GSSAPI acceptor verifyMic MIC token")) {
        return nullptr;
    }
    if (mic_bytes.empty()) {
        xsink->raiseException("KRB5-TOKEN-ERROR",
            "decoding GSSAPI acceptor verifyMic MIC token: token cannot be empty");
        return nullptr;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "gssapi acceptor verifyMic")) {
        return nullptr;
    }

    gss_buffer_desc message = GSS_C_EMPTY_BUFFER;
    message.value = message_bytes.empty() ? nullptr : message_bytes.data();
    message.length = message_bytes.size();

    gss_buffer_desc mic = GSS_C_EMPTY_BUFFER;
    mic.value = mic_bytes.data();
    mic.length = mic_bytes.size();

    gss_qop_t qop_state = 0;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_verify_mic(&min_stat, ctx, &message, &mic, &qop_state);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "verifying GSSAPI acceptor MIC");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGssMicVerifyInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("qop", (int64)qop_state, xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

int64 QoreGssAcceptorContext::getWrapSizeLimit(int64 output_size, bool confidential, int qop, ExceptionSink* xsink) {
    if (output_size < 0 || output_size > UINT32_MAX) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "output size must be between 0 and %u bytes", UINT32_MAX);
        return 0;
    }
    if (qop < 0) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "qop value cannot be negative");
        return 0;
    }
    if (ctx == GSS_C_NO_CONTEXT || !complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return 0;
    }
    if (qore_check_cancel(xsink, "checking GSSAPI acceptor wrap size limit")) {
        return 0;
    }

    OM_uint32 max_input_size = 0;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_wrap_size_limit(&min_stat, ctx, confidential ? 1 : 0, static_cast<gss_qop_t>(qop),
        static_cast<OM_uint32>(output_size), &max_input_size);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "checking GSSAPI acceptor wrap size limit");
        return 0;
    }
    return max_input_size;
}

QoreGssCredential* QoreGssAcceptorContext::getDelegatedCredential(ExceptionSink* xsink) {
    if (!complete) {
        xsink->raiseException("KRB5-GSS-STATE-ERROR", "GSSAPI context is not complete");
        return nullptr;
    }
    if (delegated_cred == GSS_C_NO_CREDENTIAL) {
        xsink->raiseException("KRB5-GSS-DELEGATION-ERROR",
            "no delegated credential available; the initiator may not have set GSS_C_DELEG_FLAG");
        return nullptr;
    }

    // Transfer ownership to the returned QoreGssCredential
    QoreGssCredential* rv = new QoreGssCredential(delegated_cred);
    delegated_cred = GSS_C_NO_CREDENTIAL;
    return rv;
}

QoreGssCredential::QoreGssCredential(gss_cred_id_t existing_cred) : cred(existing_cred) {
}

QoreGssCredential::QoreGssCredential(const QoreKrb5CredentialCache& cache, ExceptionSink* xsink) {
    if (!krb5_check_cache_access(cache.ctx, cache.cache, QSEC_READ, xsink, "importing GSSAPI credential from cache")) {
        return;
    }

    // an initiator credential of a cache without a ticket gets one with the client keytab, which is the default client
    // keytab of the process when the credential names none: the credential of code that a sandbox governs names the
    // cache and a client keytab of its isolation domain (qore#7736)
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "importing GSSAPI credential from cache")) {
        return;
    }
    if (ns.sandboxed) {
#ifdef HAVE_GSS_ACQUIRE_CRED_FROM
        // the library gets a ticket with a key of the domain's client keytab when the cache has none, and stores it and
        // the tickets that it refreshes in the cache: a request to the KDC that writes the cache
        if (!krb5_check_cache_access(cache.ctx, cache.cache, QSEC_READ | QSEC_WRITE, xsink,
                "importing GSSAPI credential from cache")
            || !krb5_network_sandbox_allows_unmanaged_library_io(xsink, "importing GSSAPI credential from cache")
            || qore_check_cancel(xsink, "importing GSSAPI credential from cache")) {
            return;
        }
        char* full_name = nullptr;
        krb5_error_code rc = krb5_cc_get_full_name(cache.ctx, cache.cache, &full_name);
        if (rc) {
            krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-CACHE-ERROR", "getting credential cache full name");
            return;
        }
        std::string ccache_name(full_name);
        krb5_free_string(cache.ctx, full_name);
        std::string client_keytab = "MEMORY:" + ns.prefix + "client";
        gss_key_value_element_desc elements[2] = {
            {"ccache", ccache_name.c_str()},
            {"client_keytab", client_keytab.c_str()},
        };
        gss_key_value_set_desc store = {2, elements};
        // the Kerberos mechanism only, as the import of a cache: no default credentials of other mechanisms
        gss_OID_set_desc mechs = {1, gss_mech_krb5};
        OM_uint32 min_stat = 0;
        OM_uint32 maj = gss_acquire_cred_from(&min_stat, GSS_C_NO_NAME, GSS_C_INDEFINITE, &mechs,
            GSS_C_INITIATE, &store, &cred, nullptr, nullptr);
        if (maj != GSS_S_COMPLETE) {
            gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat,
                "importing GSSAPI credential from credential cache");
        }
#else
        xsink->raiseException("KRB5-SANDBOX-ERROR", "importing GSSAPI credential from cache: this GSSAPI library cannot "
            "keep the client keytab of code that a sandbox governs apart from that of the process "
            "(gss_acquire_cred_from() is not available)");
#endif
        return;
    }

    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_krb5_import_cred(&min_stat, cache.cache, nullptr, nullptr, &cred);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat,
            "importing GSSAPI credential from credential cache");
        return;
    }
}

QoreGssCredential::QoreGssCredential(const QoreKrb5Keytab& keytab, const QoreKrb5Principal* principal,
        ExceptionSink* xsink) {
    if (!krb5_check_keytab_access(keytab.ctx, keytab.keytab, QSEC_READ, xsink,
            "importing GSSAPI credential from keytab")) {
        return;
    }

    // the acceptor writes every authenticator that it accepts to a replay cache, which is that of the process when
    // the credential names none: the credential of code that a sandbox governs names the keytab and a replay cache
    // of its isolation domain (qore#7756)
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "importing GSSAPI credential from keytab")) {
        return;
    }
    if (ns.sandboxed) {
#ifdef HAVE_GSS_ACQUIRE_CRED_FROM
        std::string rcache_dir, rcache_path;
        if (krb5_sandbox_rcache_name(ns, rcache_dir, rcache_path, xsink)
            || qore_check_cancel(xsink, "importing GSSAPI credential from keytab")) {
            return;
        }
        // an explicit replay cache of the credential: the library never uses the replay cache of the process for it,
        // whatever KRB5RCACHENAME, KRB5RCACHETYPE and KRB5RCACHEDIR say; never "none:", which turns replay detection
        // off
        std::string rcache = "file2:" + rcache_path;
        // the library reads a file keytab by name at every context that the credential accepts: the credential
        // names a copy of the entries of the file that the module opened and checked (qore#7767)
        Krb5PinnedKeytab pinned(keytab.ctx);
        if (pinned.pin(keytab.keytab, QSEC_READ, false, xsink, "importing GSSAPI credential from keytab")) {
            return;
        }
        char kt_name[MAX_KEYTAB_NAME_LEN] = {0};
        if (pinned.keytab) {
            if (pinned.name.size() >= sizeof(kt_name)) {
                xsink->raiseException("KRB5-KEYTAB-ERROR", "importing GSSAPI credential from keytab: keytab name "
                    "too long");
                return;
            }
            strcpy(kt_name, pinned.name.c_str());
        } else {
            krb5_error_code rc = krb5_kt_get_name(keytab.ctx, keytab.keytab, kt_name, sizeof(kt_name));
            if (rc) {
                krb5_raise_exception(xsink, keytab.ctx, rc, "KRB5-KEYTAB-ERROR", "getting keytab name");
                return;
            }
        }
        // the principal is the name of the acceptor, as with gss_krb5_import_cred()
        gss_name_t desired_name = GSS_C_NO_NAME;
        OM_uint32 min_stat = 0;
        if (principal) {
            QoreStringNodeHolder princ_str(principal->toString(xsink));
            if (*xsink) {
                return;
            }
            gss_buffer_desc name_buf = GSS_C_EMPTY_BUFFER;
            name_buf.value = const_cast<char*>(princ_str->c_str());
            name_buf.length = princ_str->size();
            OM_uint32 maj = gss_import_name(&min_stat, &name_buf, GSS_KRB5_NT_PRINCIPAL_NAME, &desired_name);
            if (maj != GSS_S_COMPLETE) {
                gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "importing keytab principal name");
                return;
            }
        }
        gss_key_value_element_desc elements[2] = {
            {"keytab", kt_name},
            {"rcache", rcache.c_str()},
        };
        gss_key_value_set_desc store = {2, elements};
        // the Kerberos mechanism only, as the import of a keytab: no default credentials of other mechanisms
        gss_OID_set_desc mechs = {1, gss_mech_krb5};
        OM_uint32 maj = gss_acquire_cred_from(&min_stat, desired_name, GSS_C_INDEFINITE, &mechs, GSS_C_ACCEPT,
            &store, &cred, nullptr, nullptr);
        if (desired_name != GSS_C_NO_NAME) {
            OM_uint32 release_min = 0;
            gss_release_name(&release_min, &desired_name);
        }
        if (maj != GSS_S_COMPLETE) {
            gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "importing GSSAPI credential from keytab");
            return;
        }
        accept_prefix = ns.prefix;
        this->rcache_dir = rcache_dir;
        this->rcache_path = rcache_path;
#else
        xsink->raiseException("KRB5-SANDBOX-ERROR", "importing GSSAPI credential from keytab: this GSSAPI library "
            "cannot keep the replay cache of an acceptor of code that a sandbox governs apart from that of the process "
            "(gss_acquire_cred_from() is not available)");
#endif
        return;
    }

    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_krb5_import_cred(&min_stat, nullptr, principal ? principal->principal : nullptr,
        keytab.keytab, &cred);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "importing GSSAPI credential from keytab");
        return;
    }
}

QoreGssCredential::QoreGssCredential(const QoreGssCredential& impersonator, const QoreKrb5Principal& user,
        ExceptionSink* xsink) {
#ifdef HAVE_GSS_ACQUIRE_CRED_IMPERSONATE_NAME
    if (impersonator.cred == GSS_C_NO_CREDENTIAL) {
        xsink->raiseException("KRB5-GSS-ARG-ERROR", "impersonator credential is not valid");
        return;
    }
    if (qore_check_cancel(xsink, "acquiring S4U2Self impersonated credential")) {
        return;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink, "acquiring S4U2Self impersonated credential")) {
        return;
    }

    // Import the user principal as a gss_name_t
    QoreStringNodeHolder princ_str(user.toString(xsink));
    if (*xsink) {
        return;
    }

    gss_buffer_desc name_buf = GSS_C_EMPTY_BUFFER;
    name_buf.value = const_cast<void*>(static_cast<const void*>(princ_str->c_str()));
    name_buf.length = princ_str->size();

    gss_name_t user_name = GSS_C_NO_NAME;
    OM_uint32 min_stat = 0;
    OM_uint32 maj = gss_import_name(&min_stat, &name_buf, GSS_KRB5_NT_PRINCIPAL_NAME, &user_name);
    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat, "importing user principal for S4U2Self");
        return;
    }

    gss_cred_id_t impersonated_cred = GSS_C_NO_CREDENTIAL;
    maj = gss_acquire_cred_impersonate_name(&min_stat, impersonator.cred, user_name, 0,
        GSS_C_NO_OID_SET, GSS_C_INITIATE, &impersonated_cred, nullptr, nullptr);

    OM_uint32 release_min = 0;
    gss_release_name(&release_min, &user_name);

    if (maj != GSS_S_COMPLETE) {
        gss_raise_exception(xsink, "KRB5-GSS-ERROR", maj, min_stat,
            "acquiring S4U2Self impersonated credential");
        return;
    }

    cred = impersonated_cred;
#else
    xsink->raiseException("KRB5-NOT-SUPPORTED",
        "S4U2Self requires gss_acquire_cred_impersonate_name (MIT krb5 1.8 or later)");
#endif
}

QoreGssCredential::~QoreGssCredential() {
    if (cred != GSS_C_NO_CREDENTIAL) {
        OM_uint32 min_stat = 0;
        gss_release_cred(&min_stat, &cred);
    }
}

QoreKrb5CredentialCache::QoreKrb5CredentialCache(const char* cache_name, bool use_default, ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    // the caches of code that a sandbox governs are those of its isolation domain (qore#7671): the default cache
    // is a memory cache of the domain, and a name refers to a cache of the domain
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "opening credential cache")) {
        return;
    }
    std::string mapped;
    if (ns.sandboxed) {
        visible_prefix = ns.prefix;
        if (use_default) {
            mapped = "MEMORY:" + ns.prefix + "default";
            use_default = false;
        } else if (cache_name && *cache_name) {
            if (krb5_map_cache_name(cache_name, ns, mapped, xsink, "opening credential cache")) {
                return;
            }
        }
        if (!mapped.empty()) {
            cache_name = mapped.c_str();
        }
    }

    if (use_default) {
        rc = krb5_cc_default(ctx, &cache);
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "opening default credential cache");
        }
        return;
    }

    if (!cache_name || !*cache_name) {
        xsink->raiseException("KRB5-CACHE-ERROR", "credential cache name cannot be empty");
        return;
    }

    rc = krb5_cc_resolve(ctx, cache_name, &cache);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "resolving credential cache");
    }
}

QoreKrb5CredentialCache::~QoreKrb5CredentialCache() {
    if (cache) {
        krb5_cc_close(ctx, cache);
    }
    if (ctx) {
        krb5_free_context(ctx);
    }
}

QoreStringNode* QoreKrb5CredentialCache::getName() const {
    // the name that the code of a sandbox gave, for that code (qore#7671)
    return new QoreStringNode(krb5_visible_cache_name(krb5_cc_get_type(ctx, cache), krb5_cc_get_name(ctx, cache),
        krb5_caller_visible_prefix(visible_prefix), false));
}

QoreStringNode* QoreKrb5CredentialCache::getType() const {
    return new QoreStringNode(krb5_cc_get_type(ctx, cache));
}

QoreStringNode* QoreKrb5CredentialCache::getFullName(ExceptionSink* xsink) const {
    char* full_name = nullptr;
    krb5_error_code rc = krb5_cc_get_full_name(ctx, cache, &full_name);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "getting credential cache full name");
        return nullptr;
    }

    QoreStringNode* rv = new QoreStringNode(krb5_visible_cache_name(krb5_cc_get_type(ctx, cache), full_name,
        krb5_caller_visible_prefix(visible_prefix), true));
    krb5_free_string(ctx, full_name);
    return rv;
}

int QoreKrb5CredentialCache::initialize(const QoreKrb5Principal& principal, ExceptionSink* xsink) {
    if (!krb5_check_cache_access(ctx, cache, QSEC_WRITE | QSEC_CREATE, xsink, "initializing credential cache")) {
        return -1;
    }

    krb5_error_code rc = krb5_cc_initialize(ctx, cache, principal.principal);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "initializing credential cache");
    }
    return 0;
}

bool QoreKrb5CredentialCache::hasPrimaryPrincipal(ExceptionSink* xsink) const {
    if (!krb5_check_cache_access(ctx, cache, QSEC_READ, xsink, "reading credential cache primary principal")) {
        return false;
    }

    krb5_principal principal = nullptr;
    krb5_error_code rc = krb5_cc_get_principal(ctx, cache, &principal);
    if (!rc) {
        krb5_free_principal(ctx, principal);
        return true;
    }
    if (krb5_is_empty_cache_error(rc)) {
        return false;
    }
    krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "reading credential cache primary principal");
    return false;
}

QoreKrb5Principal* QoreKrb5CredentialCache::getPrimaryPrincipal(ExceptionSink* xsink) const {
    if (!krb5_check_cache_access(ctx, cache, QSEC_READ, xsink, "reading credential cache primary principal")) {
        return nullptr;
    }

    krb5_principal principal = nullptr;
    krb5_error_code rc = krb5_cc_get_principal(ctx, cache, &principal);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "reading credential cache primary principal");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Principal> rv(new QoreKrb5Principal(ctx, principal, xsink));
    krb5_free_principal(ctx, principal);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

int QoreKrb5CredentialCache::storeCredentials(const QoreKrb5Credentials& c, ExceptionSink* xsink) {
    if (!krb5_check_cache_access(ctx, cache, QSEC_WRITE | QSEC_CREATE, xsink, "storing credentials")) {
        return -1;
    }

    // Copy credentials into this cache's own krb5 context to avoid cross-context use;
    // MIT krb5 APIs that accept krb5_creds expect the caller to own them in the same context.
    krb5_creds* local_creds = nullptr;
    krb5_error_code rc = krb5_copy_creds(ctx, c.creds, &local_creds);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "copying credentials");
    }

    rc = krb5_cc_store_cred(ctx, cache, local_creds);
    krb5_free_creds(ctx, local_creds);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "storing credentials");
    }
    return 0;
}

QoreListNode* QoreKrb5CredentialCache::listCredentials(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "listing credential cache")) {
        return nullptr;
    }
    if (!krb5_check_cache_access(ctx, cache, QSEC_READ, xsink, "listing credentials")) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclKrb5CredentialsInfo->getTypeInfo()), xsink);
    Krb5CredentialCacheCursorHolder cursor(ctx, cache);

    krb5_error_code rc = cursor.start();
    if (rc) {
        if (krb5_is_empty_cache_error(rc)) {
            return rv.release();
        }
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "starting credential cache enumeration");
        return nullptr;
    }

    while (true) {
        if (qore_check_cancel(xsink, "listing credential cache")) {
            return nullptr;
        }

        krb5_creds creds;
        memset(&creds, 0, sizeof(creds));
        rc = krb5_cc_next_cred(ctx, cache, &cursor.cursor, &creds);
        if (krb5_is_empty_cache_error(rc)) {
            break;
        }
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR", "enumerating credential cache");
            return nullptr;
        }

        SimpleRefHolder<QoreKrb5Credentials> c(new QoreKrb5Credentials(ctx, creds, xsink));
        krb5_free_cred_contents(ctx, &creds);
        if (*xsink) {
            return nullptr;
        }

        ReferenceHolder<QoreHashNode> info(c->getInfo(xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        rv->push(info.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    cursor.close();
    return rv.release();
}

static int krb5_set_data_from_hex(krb5_data& data, const char* data_hex, ExceptionSink* xsink, const char* context) {
    std::vector<unsigned char> bytes;
    if (!decode_hex(data_hex, bytes, xsink, "KRB5-CREDENTIALS-ERROR", context)) {
        return -1;
    }
    if (bytes.empty()) {
        xsink->raiseException("KRB5-CREDENTIALS-ERROR", "%s: data cannot be empty", context);
        return -1;
    }

    data.data = static_cast<char*>(malloc(bytes.size()));
    if (!data.data) {
        xsink->raiseException("KRB5-CREDENTIALS-ERROR", "%s: memory allocation failed", context);
        return -1;
    }

    memcpy(data.data, bytes.data(), bytes.size());
    data.length = bytes.size();
    return 0;
}

QoreKrb5Credentials::QoreKrb5Credentials(const QoreKrb5Principal& client, const QoreKrb5Principal& server,
        const char* session_key_hex, krb5_enctype enctype, krb5_timestamp start_time, krb5_timestamp end_time,
        krb5_timestamp renew_until, krb5_flags flags, const char* ticket_hex, ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    creds = static_cast<krb5_creds*>(calloc(1, sizeof(*creds)));
    if (!creds) {
        xsink->raiseException("KRB5-CREDENTIALS-ERROR", "memory allocation failed");
        return;
    }

    rc = krb5_copy_principal(ctx, client.principal, &creds->client);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CREDENTIALS-ERROR", "copying client principal");
        return;
    }

    rc = krb5_copy_principal(ctx, server.principal, &creds->server);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CREDENTIALS-ERROR", "copying server principal");
        return;
    }

    SecureBytes key_data;
    if (!decode_hex(session_key_hex, key_data, xsink, "KRB5-CREDENTIALS-ERROR", "decoding session key")) {
        return;
    }
    if (key_data.empty()) {
        xsink->raiseException("KRB5-CREDENTIALS-ERROR", "session key cannot be empty");
        return;
    }

    krb5_keyblock* keyblock = nullptr;
    rc = krb5_init_keyblock(ctx, enctype, key_data.size(), &keyblock);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CREDENTIALS-ERROR", "allocating session keyblock");
        return;
    }

    memcpy(keyblock->contents, key_data.data(), key_data.size());
    creds->keyblock = *keyblock;
    keyblock->contents = nullptr;
    keyblock->length = 0;
    krb5_free_keyblock(ctx, keyblock);

    creds->times.starttime = start_time;
    creds->times.authtime = start_time;
    creds->times.endtime = end_time;
    creds->times.renew_till = renew_until;
    creds->ticket_flags = flags;

    if (krb5_set_data_from_hex(creds->ticket, ticket_hex, xsink, "decoding ticket data")) {
        return;
    }
}

QoreKrb5Credentials::QoreKrb5Credentials(krb5_context source_ctx, const krb5_creds& source_creds,
        ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    rc = krb5_copy_creds(source_ctx, &source_creds, &creds);
    if (rc) {
        krb5_raise_exception(xsink, source_ctx, rc, "KRB5-CREDENTIALS-ERROR", "copying credentials");
    }
}

QoreKrb5Credentials::~QoreKrb5Credentials() {
    if (creds) {
        krb5_free_creds(ctx, creds);
    }
    if (ctx) {
        krb5_free_context(ctx);
    }
}

QoreHashNode* QoreKrb5Credentials::getInfo(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclKrb5CredentialsInfo, xsink), xsink);

    ReferenceHolder<QoreStringNode> client(
        krb5_unparse_principal(ctx, creds->client, xsink, "KRB5-CREDENTIALS-ERROR", "rendering client principal"), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreStringNode> server(
        krb5_unparse_principal(ctx, creds->server, xsink, "KRB5-CREDENTIALS-ERROR", "rendering server principal"), xsink);
    if (*xsink) {
        return nullptr;
    }

    char enctype_name[128] = {0};
    if (krb5_enctype_to_name(creds->keyblock.enctype, false, enctype_name, sizeof(enctype_name))) {
        snprintf(enctype_name, sizeof(enctype_name), "etype-%d", static_cast<int>(creds->keyblock.enctype));
    }

    rv->setKeyValue("client", client.release(), xsink);
    rv->setKeyValue("server", server.release(), xsink);
    rv->setKeyValue("enctype", (int64)creds->keyblock.enctype, xsink);
    rv->setKeyValue("enctype_name", new QoreStringNode(enctype_name), xsink);
    rv->setKeyValue("start_time", (int64)creds->times.starttime, xsink);
    rv->setKeyValue("end_time", (int64)creds->times.endtime, xsink);
    rv->setKeyValue("renew_until", (int64)creds->times.renew_till, xsink);
    rv->setKeyValue("ticket_flags", (int64)creds->ticket_flags, xsink);
    rv->setKeyValue("is_skey", (bool)creds->is_skey, xsink);
    rv->setKeyValue("ticket_size", (int64)creds->ticket.length, xsink);
    if (*xsink) {
        return nullptr;
    }

    return rv.release();
}

QoreKrb5Principal* QoreKrb5Credentials::getClientPrincipal(ExceptionSink* xsink) const {
    return new QoreKrb5Principal(ctx, creds->client, xsink);
}

QoreKrb5Principal* QoreKrb5Credentials::getServerPrincipal(ExceptionSink* xsink) const {
    return new QoreKrb5Principal(ctx, creds->server, xsink);
}

QoreKrb5Context::QoreKrb5Context(ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
    }
}

QoreKrb5Context::~QoreKrb5Context() {
    if (ctx) {
        krb5_free_context(ctx);
    }
}

QoreStringNode* QoreKrb5Context::getDefaultRealm(ExceptionSink* xsink) const {
    // the host's Kerberos configuration (qore#6844)
    if (!krb5_caller_may_read_host_config()) {
        xsink->raiseException("KRB5-REALM-ERROR", "the default Kerberos realm of the host is not available to code "
            "restricted from external information");
        return nullptr;
    }
    char* realm = nullptr;
    krb5_error_code rc = krb5_get_default_realm(ctx, &realm);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-REALM-ERROR", "getting default kerberos realm");
        return nullptr;
    }

    QoreStringNode* rv = new QoreStringNode(realm);
    krb5_free_default_realm(ctx, realm);
    return rv;
}

QoreStringNode* QoreKrb5Context::getDefaultCredentialCacheName(ExceptionSink* xsink) const {
    // the default cache of code that a sandbox governs is a memory cache of its isolation domain (qore#7671)
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "getting the default credential cache name")) {
        return nullptr;
    }
    if (ns.sandboxed) {
        return new QoreStringNode("MEMORY:default");
    }
    if (!krb5_check_host_credential(xsink, "KRB5-CACHE-ERROR", "getting the default credential cache name")) {
        return nullptr;
    }
    const char* name = krb5_cc_default_name(ctx);
    if (!name || !*name) {
        xsink->raiseException("KRB5-CACHE-ERROR", "the default credential cache name is not available");
        return nullptr;
    }

    return new QoreStringNode(name);
}

QoreStringNode* QoreKrb5Context::getDefaultKeytabName(ExceptionSink* xsink) const {
    // the default keytab of code that a sandbox governs is a memory keytab of its isolation domain (qore#7736)
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "getting the default keytab name")) {
        return nullptr;
    }
    if (ns.sandboxed) {
        return new QoreStringNode("MEMORY:default");
    }
    if (!krb5_check_host_credential(xsink, "KRB5-KEYTAB-ERROR", "getting the default keytab name")) {
        return nullptr;
    }
    char name[MAX_KEYTAB_NAME_LEN] = {0};
    krb5_error_code rc = krb5_kt_default_name(ctx, name, sizeof(name));
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "getting default keytab name");
        return nullptr;
    }

    return new QoreStringNode(name);
}

QoreKrb5CredentialCache* QoreKrb5Context::openCredentialCache(const char* cache_name, ExceptionSink* xsink) const {
    return new QoreKrb5CredentialCache(cache_name, false, xsink);
}

QoreKrb5CredentialCache* QoreKrb5Context::openDefaultCredentialCache(ExceptionSink* xsink) const {
    if (!krb5_check_default_store(xsink, "KRB5-CACHE-ERROR", "opening the default credential cache")) {
        return nullptr;
    }
    return new QoreKrb5CredentialCache(nullptr, true, xsink);
}

QoreKrb5Keytab* QoreKrb5Context::openKeytab(const char* keytab_name, ExceptionSink* xsink) const {
    return new QoreKrb5Keytab(keytab_name, false, xsink);
}

QoreKrb5Keytab* QoreKrb5Context::openDefaultKeytab(ExceptionSink* xsink) const {
    if (!krb5_check_default_store(xsink, "KRB5-KEYTAB-ERROR", "opening the default keytab")) {
        return nullptr;
    }
    return new QoreKrb5Keytab(nullptr, true, xsink);
}

QoreKrb5CredentialCache* QoreKrb5Context::createMemoryCredentialCache(const QoreKrb5Principal& principal,
        const char* cache_name, ExceptionSink* xsink) const {
    if (!cache_name || !*cache_name) {
        xsink->raiseException("KRB5-CACHE-ERROR", "memory credential cache name cannot be empty");
        return nullptr;
    }

    std::string full_name = "MEMORY:";
    full_name += cache_name;
    SimpleRefHolder<QoreKrb5CredentialCache> cache(new QoreKrb5CredentialCache(full_name.c_str(), false, xsink));
    if (*xsink) {
        return nullptr;
    }
    if (cache->initialize(principal, xsink)) {
        return nullptr;
    }
    return cache.release();
}

class QoreKrb5InitCredsOptions {
public:
    krb5_context kctx = nullptr;
    krb5_get_init_creds_opt* opt = nullptr;
    krb5_deltat start_time = 0;
    std::string service;
    std::vector<krb5_enctype> enctypes;
    std::vector<krb5_ccache> ccaches;

    DLLLOCAL QoreKrb5InitCredsOptions(krb5_context ctx, const QoreHashNode* opts_hash, ExceptionSink* xsink)
            : kctx(ctx) {
        krb5_error_code rc = krb5_get_init_creds_opt_alloc(ctx, &opt);
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR",
                "allocating initial credential options");
            return;
        }

        // Enterprise service usage is noninteractive; never prompt unless explicitly requested.
        krb5_get_init_creds_opt_set_change_password_prompt(opt, 0);

        if (!opts_hash) {
            return;
        }

        parse(ctx, opts_hash, xsink);
    }

    DLLLOCAL ~QoreKrb5InitCredsOptions() {
        if (!kctx) {
            return;
        }
        if (opt) {
            krb5_get_init_creds_opt_free(kctx, opt);
        }
        for (krb5_ccache ccache : ccaches) {
            krb5_cc_close(kctx, ccache);
        }
    }

    DLLLOCAL const char* serviceName() const {
        return service.empty() ? nullptr : service.c_str();
    }

private:
    DLLLOCAL static bool hasOption(const QoreHashNode* h, const char* key, QoreValue& v) {
        v = h->getKeyValue(key);
        return !v.isNullOrNothing();
    }

    DLLLOCAL static bool getStringOption(const QoreHashNode* h, const char* key, std::string& out,
            ExceptionSink* xsink) {
        QoreValue v;
        if (!hasOption(h, key, v)) {
            return false;
        }

        QoreStringValueHelper str(v, QCS_UTF8, xsink);
        if (*xsink) {
            return false;
        }
        if (!str->c_str() || !*str->c_str()) {
            xsink->raiseException("KRB5-INIT-CREDS-ERROR", "option '%s' cannot be empty", key);
            return false;
        }
        QoreStringMaker what("option '%s'", key);
        if (krb5_check_no_nul(*str, what.c_str(), "options", "KRB5-INIT-CREDS-ERROR", false, xsink)) {
            return false;
        }
        out = str->c_str();
        return true;
    }

    DLLLOCAL static bool getDeltatOption(const QoreHashNode* h, const char* key, krb5_deltat& out,
            ExceptionSink* xsink) {
        QoreValue v;
        if (!hasOption(h, key, v)) {
            return false;
        }

        int64 value = v.getAsBigInt();
        if (value < 0 || value > INT32_MAX) {
            xsink->raiseException("KRB5-INIT-CREDS-ERROR",
                "option '%s' must be between 0 and %d seconds", key, INT32_MAX);
            return false;
        }
        out = static_cast<krb5_deltat>(value);
        return true;
    }

    DLLLOCAL static bool getBoolOption(const QoreHashNode* h, const char* key, bool& out) {
        QoreValue v;
        if (!hasOption(h, key, v)) {
            return false;
        }
        out = v.getAsBool();
        return true;
    }

    DLLLOCAL int addCcacheOption(krb5_context ctx, const char* key, const char* name, int access_mode,
            ExceptionSink* xsink) {
        krb5_ccache ccache = nullptr;
        // a cache of the isolation domain of code that a sandbox governs (qore#7671)
        Krb5CacheNamespace ns;
        if (krb5_cache_namespace(ns, xsink, "using initial-credential cache option")) {
            return -1;
        }
        std::string mapped;
        if (krb5_map_cache_name(name, ns, mapped, xsink, "using initial-credential cache option")) {
            return -1;
        }
        krb5_error_code rc = krb5_cc_resolve(ctx, mapped.c_str(), &ccache);
        if (rc) {
            return krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR",
                "resolving credential cache option");
        }

        if (!krb5_check_cache_access(ctx, ccache, access_mode, xsink, "using initial-credential cache option")) {
            krb5_cc_close(ctx, ccache);
            return -1;
        }

        if (!strcmp(key, "fast_ccache_name")) {
            rc = krb5_get_init_creds_opt_set_fast_ccache(ctx, opt, ccache);
        } else if (!strcmp(key, "in_ccache_name")) {
            rc = krb5_get_init_creds_opt_set_in_ccache(ctx, opt, ccache);
        } else {
            rc = krb5_get_init_creds_opt_set_out_ccache(ctx, opt, ccache);
        }
        if (rc) {
            krb5_cc_close(ctx, ccache);
            return krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR",
                "setting credential cache option");
        }

        ccaches.push_back(ccache);
        return 0;
    }

    DLLLOCAL void parse(krb5_context ctx, const QoreHashNode* h, ExceptionSink* xsink) {
        getStringOption(h, "service", service, xsink);
        if (*xsink) {
            return;
        }

        getDeltatOption(h, "start_time", start_time, xsink);
        if (*xsink) {
            return;
        }

        krb5_deltat delta = 0;
        if (getDeltatOption(h, "ticket_lifetime", delta, xsink)) {
            krb5_get_init_creds_opt_set_tkt_life(opt, delta);
        }
        if (*xsink) {
            return;
        }
        if (getDeltatOption(h, "renew_lifetime", delta, xsink)) {
            krb5_get_init_creds_opt_set_renew_life(opt, delta);
        }
        if (*xsink) {
            return;
        }

        bool b = false;
        if (getBoolOption(h, "forwardable", b)) {
            krb5_get_init_creds_opt_set_forwardable(opt, b ? 1 : 0);
        }
        if (getBoolOption(h, "proxiable", b)) {
            krb5_get_init_creds_opt_set_proxiable(opt, b ? 1 : 0);
        }
        if (getBoolOption(h, "canonicalize", b)) {
            krb5_get_init_creds_opt_set_canonicalize(opt, b ? 1 : 0);
        }
        if (getBoolOption(h, "anonymous", b)) {
            krb5_get_init_creds_opt_set_anonymous(opt, b ? 1 : 0);
        }
        if (getBoolOption(h, "change_password_prompt", b)) {
            krb5_get_init_creds_opt_set_change_password_prompt(opt, b ? 1 : 0);
        }

        QoreValue v;
        if (hasOption(h, "pac_request", v)) {
            krb5_error_code rc = krb5_get_init_creds_opt_set_pac_request(ctx, opt, v.getAsBool() ? 1 : 0);
            if (rc) {
                krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR", "setting PAC request option");
                return;
            }
        }
        if (hasOption(h, "fast_required", v) && v.getAsBool()) {
            krb5_error_code rc = krb5_get_init_creds_opt_set_fast_flags(ctx, opt, KRB5_FAST_REQUIRED);
            if (rc) {
                krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR", "setting FAST required option");
                return;
            }
        }

        std::string ccache_name;
        if (getStringOption(h, "fast_ccache_name", ccache_name, xsink)) {
            if (addCcacheOption(ctx, "fast_ccache_name", ccache_name.c_str(), QSEC_READ, xsink)) {
                return;
            }
        }
        if (*xsink) {
            return;
        }
        ccache_name.clear();
        if (getStringOption(h, "in_ccache_name", ccache_name, xsink)) {
            if (addCcacheOption(ctx, "in_ccache_name", ccache_name.c_str(), QSEC_READ, xsink)) {
                return;
            }
        }
        if (*xsink) {
            return;
        }
        ccache_name.clear();
        if (getStringOption(h, "out_ccache_name", ccache_name, xsink)) {
            if (addCcacheOption(ctx, "out_ccache_name", ccache_name.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
                return;
            }
        }
        if (*xsink) {
            return;
        }

        if (hasOption(h, "enctypes", v)) {
            QoreCheckedValueHolder holder(xsink);
            const QoreListNode* l = holder.resolve<const QoreListNode>(v, "KRB5-INIT-CREDS-ERROR",
                "option 'enctypes'");
            if (!l) {
                return;
            }
            if (l->empty()) {
                xsink->raiseException("KRB5-INIT-CREDS-ERROR", "option 'enctypes' cannot be empty");
                return;
            }
            enctypes.reserve(l->size());
            for (size_t i = 0; i < l->size(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "parsing krb5 enctypes option")) {
                    return;
                }

                int64 etype = l->retrieveEntry(i).getAsBigInt();
                if (etype <= 0 || etype > INT32_MAX) {
                    xsink->raiseException("KRB5-INIT-CREDS-ERROR",
                        "option 'enctypes' has invalid enctype value at index %d", static_cast<int>(i));
                    return;
                }
                enctypes.push_back(static_cast<krb5_enctype>(etype));
            }

            krb5_get_init_creds_opt_set_etype_list(opt, enctypes.data(), enctypes.size());
        }
    }
};

QoreKrb5Credentials* QoreKrb5Context::acquireCredentialsWithPassword(const QoreKrb5Principal& principal,
        const char* password, const QoreHashNode* opts_hash, ExceptionSink* xsink) const {
    if (!password || !*password) {
        xsink->raiseException("KRB5-INIT-CREDS-ERROR", "password cannot be empty");
        return nullptr;
    }
    if (qore_check_cancel(xsink, "acquiring initial credentials with password")) {
        return nullptr;
    }

    QoreKrb5InitCredsOptions opts(ctx, opts_hash, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink,
            "acquiring initial credentials with password")) {
        return nullptr;
    }

    krb5_creds creds;
    memset(&creds, 0, sizeof(creds));
    krb5_error_code rc = krb5_get_init_creds_password(ctx, &creds, principal.principal,
        const_cast<char*>(password), nullptr, nullptr, opts.start_time, opts.serviceName(), opts.opt);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR",
            "acquiring initial credentials with password");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Credentials> rv(new QoreKrb5Credentials(ctx, creds, xsink));
    krb5_free_cred_contents(ctx, &creds);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreKrb5Credentials* QoreKrb5Context::acquireCredentialsWithKeytab(const QoreKrb5Principal& principal,
        const QoreKrb5Keytab& keytab, const QoreHashNode* opts_hash, ExceptionSink* xsink) const {
    if (!krb5_check_keytab_access(keytab.ctx, keytab.keytab, QSEC_READ, xsink,
            "acquiring initial credentials with keytab")) {
        return nullptr;
    }
    if (qore_check_cancel(xsink, "acquiring initial credentials with keytab")) {
        return nullptr;
    }

    QoreKrb5InitCredsOptions opts(ctx, opts_hash, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink,
            "acquiring initial credentials with keytab")) {
        return nullptr;
    }

    // the keys of the file that the module opened and checked (qore#7767)
    Krb5PinnedKeytab pinned(keytab.ctx);
    if (pinned.pin(keytab.keytab, QSEC_READ, false, xsink, "acquiring initial credentials with keytab")) {
        return nullptr;
    }

    krb5_creds creds;
    memset(&creds, 0, sizeof(creds));
    krb5_error_code rc = krb5_get_init_creds_keytab(ctx, &creds, principal.principal, pinned.use(keytab.keytab),
        opts.start_time, opts.serviceName(), opts.opt);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-INIT-CREDS-ERROR",
            "acquiring initial credentials with keytab");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Credentials> rv(new QoreKrb5Credentials(ctx, creds, xsink));
    krb5_free_cred_contents(ctx, &creds);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreKrb5Credentials* QoreKrb5Context::renewCredentials(const QoreKrb5CredentialCache& cache,
        const QoreKrb5Principal& client, ExceptionSink* xsink) const {
    if (!krb5_check_cache_access(cache.ctx, cache.cache, QSEC_READ, xsink, "renewing credentials from cache")) {
        return nullptr;
    }
    if (qore_check_cancel(xsink, "renewing credentials")) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink, "renewing credentials")) {
        return nullptr;
    }

    Krb5PrincipalHolder client_principal(cache.ctx);
    krb5_error_code rc = krb5_copy_principal(cache.ctx, client.principal, client_principal.out());
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-RENEW-ERROR",
            "copying client principal for credential renewal");
        return nullptr;
    }

    krb5_creds creds;
    memset(&creds, 0, sizeof(creds));
    Krb5CredsContentsHolder creds_holder(cache.ctx, &creds);
    rc = krb5_get_renewed_creds(cache.ctx, &creds, client_principal.principal, cache.cache, nullptr);
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-RENEW-ERROR", "renewing credentials");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Credentials> rv(new QoreKrb5Credentials(cache.ctx, creds, xsink));
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreKrb5Credentials* QoreKrb5Context::acquireServiceCredentials(const QoreKrb5CredentialCache& cache,
        const QoreKrb5Principal& service, ExceptionSink* xsink) const {
    if (!krb5_check_cache_access(cache.ctx, cache.cache, QSEC_READ | QSEC_WRITE, xsink,
            "acquiring service credentials from cache")) {
        return nullptr;
    }
    if (qore_check_cancel(xsink, "acquiring service credentials")) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink, "acquiring service credentials")) {
        return nullptr;
    }

    krb5_creds in_creds;
    memset(&in_creds, 0, sizeof(in_creds));
    Krb5CredsContentsHolder in_creds_holder(cache.ctx, &in_creds);

    // Get the cache's primary principal as the client
    Krb5PrincipalHolder cache_principal(cache.ctx);
    krb5_error_code rc = krb5_cc_get_principal(cache.ctx, cache.cache, cache_principal.out());
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-SERVICE-CREDS-ERROR",
            "reading cache principal for TGS request");
        return nullptr;
    }

    in_creds.client = cache_principal.release();

    rc = krb5_copy_principal(cache.ctx, service.principal, &in_creds.server);
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-SERVICE-CREDS-ERROR",
            "copying service principal for TGS request");
        return nullptr;
    }

    krb5_creds* out_creds = nullptr;
    rc = krb5_get_credentials(cache.ctx, 0, cache.cache, &in_creds, &out_creds);
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-SERVICE-CREDS-ERROR",
            "acquiring service credentials via TGS");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Credentials> rv(new QoreKrb5Credentials(cache.ctx, *out_creds, xsink));
    krb5_free_creds(cache.ctx, out_creds);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreKrb5Credentials* QoreKrb5Context::acquireS4U2ProxyCredentials(const QoreKrb5CredentialCache& cache,
        const QoreKrb5Credentials& evidence, const QoreKrb5Principal& target, ExceptionSink* xsink) const {
#ifdef HAVE_KRB5_GC_CONSTRAINED_DELEGATION
    if (!krb5_check_cache_access(cache.ctx, cache.cache, QSEC_READ | QSEC_WRITE, xsink,
            "acquiring S4U2Proxy credentials from cache")) {
        return nullptr;
    }
    if (qore_check_cancel(xsink, "acquiring S4U2Proxy credentials")) {
        return nullptr;
    }
    if (!krb5_network_sandbox_allows_unmanaged_library_io(xsink, "acquiring S4U2Proxy credentials")) {
        return nullptr;
    }

    krb5_creds in_creds;
    memset(&in_creds, 0, sizeof(in_creds));
    Krb5CredsContentsHolder in_creds_holder(cache.ctx, &in_creds);

    // Get the cache's primary principal as the client
    Krb5PrincipalHolder cache_principal(cache.ctx);
    krb5_error_code rc = krb5_cc_get_principal(cache.ctx, cache.cache, cache_principal.out());
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-S4U-PROXY-ERROR",
            "reading cache principal for S4U2Proxy request");
        return nullptr;
    }

    in_creds.client = cache_principal.release();

    rc = krb5_copy_principal(cache.ctx, target.principal, &in_creds.server);
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-S4U-PROXY-ERROR",
            "copying target principal for S4U2Proxy request");
        return nullptr;
    }

    // Copy the evidence ticket into second_ticket
    if (evidence.creds && evidence.creds->ticket.length > 0) {
        krb5_data* ticket_copy = nullptr;
        rc = krb5_copy_data(cache.ctx, &evidence.creds->ticket, &ticket_copy);
        if (rc) {
            krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-S4U-PROXY-ERROR",
                "copying evidence ticket for S4U2Proxy request");
            return nullptr;
        }
        in_creds.second_ticket = *ticket_copy;
        // Free the outer krb5_data struct but keep the copied data buffer
        // which is now owned by in_creds (freed by krb5_free_cred_contents)
        free(ticket_copy);
    } else {
        xsink->raiseException("KRB5-S4U-PROXY-ERROR", "evidence ticket is empty or invalid");
        return nullptr;
    }

    krb5_creds* out_creds = nullptr;
    rc = krb5_get_credentials(cache.ctx, KRB5_GC_CONSTRAINED_DELEGATION, cache.cache, &in_creds, &out_creds);
    if (rc) {
        krb5_raise_exception(xsink, cache.ctx, rc, "KRB5-S4U-PROXY-ERROR",
            "acquiring S4U2Proxy credentials");
        return nullptr;
    }

    SimpleRefHolder<QoreKrb5Credentials> rv(new QoreKrb5Credentials(cache.ctx, *out_creds, xsink));
    krb5_free_creds(cache.ctx, out_creds);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
#else
    xsink->raiseException("KRB5-NOT-SUPPORTED",
        "S4U2Proxy requires KRB5_GC_CONSTRAINED_DELEGATION (MIT krb5 1.8 or later)");
    return nullptr;
#endif
}

QoreListNode* QoreKrb5Context::listCredentialCaches(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "listing credential caches")) {
        return nullptr;
    }

    // the listing enumerates the host's cache collection: it is refused to all code that may not receive the host's
    // secrets, also to code that a sandbox governs (qore#6844)
    if (!krb5_check_host_credential(xsink, "KRB5-CACHE-ERROR", "listing the credential caches of the host")) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclKrb5CredentialCacheInfo->getTypeInfo()), xsink);
    Krb5CccolCursorHolder cursor(ctx);
    // the caches of code that a sandbox governs are listed with the names that it gave them (qore#7671)
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "listing credential caches")) {
        return nullptr;
    }

    krb5_error_code rc = cursor.start();
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR",
            "starting credential cache collection enumeration");
        return nullptr;
    }

    while (true) {
        if (qore_check_cancel(xsink, "listing credential caches")) {
            return nullptr;
        }

        krb5_ccache cc = nullptr;
        rc = krb5_cccol_cursor_next(ctx, cursor.cursor, &cc);
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-CACHE-ERROR",
                "enumerating credential cache collection");
            return nullptr;
        }
        if (!cc) {
            break;
        }

        ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclKrb5CredentialCacheInfo, xsink), xsink);
        if (*xsink) {
            krb5_cc_close(ctx, cc);
            return nullptr;
        }

        const char* type = krb5_cc_get_type(ctx, cc);
        const char* name = krb5_cc_get_name(ctx, cc);
        bool accessible = krb5_check_cache_access(ctx, cc, QSEC_READ, xsink,
            "listing credential cache collection entry");
        if (!accessible) {
            xsink->clear();
            // the caches that are not file based of other code are not visible to code that a sandbox governs
            // (qore#7671)
            if (type && krb5_cache_backend_is_non_filesystem(type)) {
                krb5_cc_close(ctx, cc);
                continue;
            }
        }

        info->setKeyValue("type", new QoreStringNode(type ? type : ""), xsink);
        info->setKeyValue("accessible", accessible, xsink);

        if (!accessible) {
            info->setKeyValue("name", new QoreStringNode(""), xsink);
            info->setKeyValue("full_name", new QoreStringNode(""), xsink);
            info->setKeyValue("has_principal", false, xsink);
            info->setKeyValue("principal", QoreValue(), xsink);
        } else {
            info->setKeyValue("name", new QoreStringNode(krb5_visible_cache_name(type, name ? name : "", ns.prefix,
                false)), xsink);

            char* full_name = nullptr;
            rc = krb5_cc_get_full_name(ctx, cc, &full_name);
            if (!rc && full_name) {
                info->setKeyValue("full_name", new QoreStringNode(krb5_visible_cache_name(type, full_name, ns.prefix,
                    true)), xsink);
                krb5_free_string(ctx, full_name);
            } else {
                info->setKeyValue("full_name", new QoreStringNode(""), xsink);
            }

            krb5_principal princ = nullptr;
            rc = krb5_cc_get_principal(ctx, cc, &princ);
            if (!rc && princ) {
                info->setKeyValue("has_principal", true, xsink);
                QoreStringNode* princ_str = krb5_unparse_principal(ctx, princ, xsink, "KRB5-CACHE-ERROR",
                    "rendering credential cache principal");
                krb5_free_principal(ctx, princ);
                if (*xsink) {
                    xsink->clear();
                    info->setKeyValue("has_principal", false, xsink);
                    info->setKeyValue("principal", QoreValue(), xsink);
                } else {
                    info->setKeyValue("principal", princ_str, xsink);
                }
            } else {
                info->setKeyValue("has_principal", false, xsink);
                info->setKeyValue("principal", QoreValue(), xsink);
            }
        }

        krb5_cc_close(ctx, cc);

        if (*xsink) {
            return nullptr;
        }
        rv->push(info.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreKrb5Keytab::QoreKrb5Keytab(const char* keytab_name, bool use_default, ExceptionSink* xsink) {
    krb5_error_code rc = krb5_init_context(&ctx);
    if (rc) {
        krb5_raise_exception(xsink, nullptr, rc, "KRB5-INIT-ERROR", "initializing kerberos context");
        return;
    }

    // the keytabs of code that a sandbox governs are those of its isolation domain (qore#7736): the default keytab
    // is a memory keytab of the domain, and a memory keytab name refers to a keytab of the domain
    Krb5CacheNamespace ns;
    if (krb5_cache_namespace(ns, xsink, "opening keytab")) {
        return;
    }
    std::string mapped;
    if (ns.sandboxed) {
        visible_prefix = ns.prefix;
        if (use_default) {
            mapped = "MEMORY:" + ns.prefix + "default";
            use_default = false;
        } else if (keytab_name && *keytab_name) {
            krb5_map_keytab_name(keytab_name, ns, mapped);
        }
        if (!mapped.empty()) {
            keytab_name = mapped.c_str();
        }
    }

    if (use_default) {
        rc = krb5_kt_default(ctx, &keytab);
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "opening default keytab");
        }
        return;
    }

    if (!keytab_name || !*keytab_name) {
        xsink->raiseException("KRB5-KEYTAB-ERROR", "keytab name cannot be empty");
        return;
    }

    rc = krb5_kt_resolve(ctx, keytab_name, &keytab);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "resolving keytab");
    }
}

QoreKrb5Keytab::~QoreKrb5Keytab() {
    if (keytab) {
        krb5_kt_close(ctx, keytab);
    }
    if (ctx) {
        krb5_free_context(ctx);
    }
}

QoreStringNode* QoreKrb5Keytab::getName(ExceptionSink* xsink) const {
    char name[MAX_KEYTAB_NAME_LEN] = {0};
    krb5_error_code rc = krb5_kt_get_name(ctx, keytab, name, sizeof(name));
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "getting keytab name");
        return nullptr;
    }

    // the name that the code of a sandbox gave, for that code (qore#7736)
    return new QoreStringNode(krb5_visible_cache_name(krb5_kt_get_type(ctx, keytab), name,
        krb5_caller_visible_prefix(visible_prefix), true));
}

QoreStringNode* QoreKrb5Keytab::getType() const {
    return new QoreStringNode(krb5_kt_get_type(ctx, keytab));
}

static QoreHashNode* krb5_keytab_entry_to_hash(krb5_context ctx, const krb5_keytab_entry& entry, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclKrb5KeytabEntryInfo, xsink), xsink);

    ReferenceHolder<QoreStringNode> principal(
        krb5_unparse_principal(ctx, entry.principal, xsink, "KRB5-KEYTAB-ERROR", "rendering keytab principal"), xsink);
    if (*xsink) {
        return nullptr;
    }

    char enctype_name[128] = {0};
    if (krb5_enctype_to_name(entry.key.enctype, false, enctype_name, sizeof(enctype_name))) {
        snprintf(enctype_name, sizeof(enctype_name), "etype-%d", static_cast<int>(entry.key.enctype));
    }

    rv->setKeyValue("principal", principal.release(), xsink);
    rv->setKeyValue("kvno", (int64)entry.vno, xsink);
    rv->setKeyValue("enctype", (int64)entry.key.enctype, xsink);
    rv->setKeyValue("enctype_name", new QoreStringNode(enctype_name), xsink);
    rv->setKeyValue("timestamp", (int64)entry.timestamp, xsink);
    rv->setKeyValue("key_size", (int64)entry.key.length, xsink);
    if (*xsink) {
        return nullptr;
    }

    return rv.release();
}

bool QoreKrb5Keytab::hasContent(ExceptionSink* xsink) const {
    if (!krb5_check_keytab_access(ctx, keytab, QSEC_READ, xsink, "checking keytab content")) {
        return false;
    }

    // the file that the module opened and checked (qore#7767)
    Krb5PinnedKeytab pinned(ctx);
    if (pinned.pin(keytab, QSEC_READ, true, xsink, "checking keytab content")) {
        return false;
    }
    if (pinned.missing) {
        return false;
    }
    krb5_error_code rc = krb5_kt_have_content(ctx, pinned.use(keytab));
    if (!rc) {
        return true;
    }
    if (rc == KRB5_KT_NOTFOUND) {
        return false;
    }

    krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "checking keytab content");
    return false;
}

int QoreKrb5Keytab::addEntry(const QoreKrb5Principal& principal, const char* key_hex, krb5_enctype enctype,
        krb5_kvno kvno, ExceptionSink* xsink) {
    if (!krb5_check_keytab_access(ctx, keytab, QSEC_WRITE | QSEC_CREATE, xsink, "adding keytab entry")) {
        return -1;
    }

    SecureBytes key_data;
    if (!decode_hex(key_hex, key_data, xsink, "KRB5-KEYTAB-ERROR", "adding keytab entry")) {
        return -1;
    }
    if (key_data.empty()) {
        xsink->raiseException("KRB5-KEYTAB-ERROR", "adding keytab entry: key data cannot be empty");
        return -1;
    }

    krb5_keytab_entry entry;
    memset(&entry, 0, sizeof(entry));

    krb5_error_code rc = krb5_copy_principal(ctx, principal.principal, &entry.principal);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "copying keytab principal");
    }

    krb5_keyblock* keyblock = nullptr;
    rc = krb5_init_keyblock(ctx, enctype, key_data.size(), &keyblock);
    if (rc) {
        krb5_free_principal(ctx, entry.principal);
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "allocating keytab keyblock");
    }

    memcpy(keyblock->contents, key_data.data(), key_data.size());
    entry.key = *keyblock;
    keyblock->contents = nullptr;
    keyblock->length = 0;
    krb5_free_keyblock(ctx, keyblock);

    entry.vno = kvno;
    entry.timestamp = time(nullptr);

    // the file that the module opened and checked, written in place (qore#7767)
    Krb5PinnedKeytab pinned(ctx);
    if (pinned.pin(keytab, QSEC_WRITE | QSEC_CREATE, false, xsink, "adding keytab entry")) {
        krb5_free_keytab_entry_contents(ctx, &entry);
        return -1;
    }
    pinned.rewind();
    rc = krb5_kt_add_entry(ctx, pinned.use(keytab), &entry);
    krb5_free_keytab_entry_contents(ctx, &entry);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "adding keytab entry");
    }

    return 0;
}

QoreHashNode* QoreKrb5Keytab::getEntry(const QoreKrb5Principal& principal, krb5_kvno kvno, krb5_enctype enctype,
        ExceptionSink* xsink) const {
    if (!krb5_check_keytab_access(ctx, keytab, QSEC_READ, xsink, "reading keytab entry")) {
        return nullptr;
    }

    // the file that the module opened and checked (qore#7767)
    Krb5PinnedKeytab pinned(ctx);
    if (pinned.pin(keytab, QSEC_READ, false, xsink, "reading keytab entry")) {
        return nullptr;
    }

    krb5_keytab_entry entry;
    memset(&entry, 0, sizeof(entry));

    krb5_error_code rc = krb5_kt_get_entry(ctx, pinned.use(keytab), principal.principal, kvno, enctype, &entry);
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "reading keytab entry");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(krb5_keytab_entry_to_hash(ctx, entry, xsink), xsink);
    krb5_free_keytab_entry_contents(ctx, &entry);
    if (*xsink) {
        return nullptr;
    }

    return rv.release();
}

QoreListNode* QoreKrb5Keytab::listEntries(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "listing keytab entries")) {
        return nullptr;
    }
    if (!krb5_check_keytab_access(ctx, keytab, QSEC_READ, xsink, "listing keytab entries")) {
        return nullptr;
    }

    // the file that the module opened and checked (qore#7767)
    Krb5PinnedKeytab pinned(ctx);
    if (pinned.pin(keytab, QSEC_READ, false, xsink, "listing keytab entries")) {
        return nullptr;
    }
    krb5_keytab kt = pinned.use(keytab);

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclKrb5KeytabEntryInfo->getTypeInfo()), xsink);
    Krb5KeytabCursorHolder cursor(ctx, kt);

    krb5_error_code rc = cursor.start();
    if (rc) {
        krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "starting keytab enumeration");
        return nullptr;
    }

    while (true) {
        if (qore_check_cancel(xsink, "listing keytab entries")) {
            return nullptr;
        }

        krb5_keytab_entry entry;
        memset(&entry, 0, sizeof(entry));
        rc = krb5_kt_next_entry(ctx, kt, &entry, &cursor.cursor);
        if (rc == KRB5_KT_END) {
            break;
        }
        if (rc) {
            krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "enumerating keytab entries");
            return nullptr;
        }

        ReferenceHolder<QoreHashNode> info(krb5_keytab_entry_to_hash(ctx, entry, xsink), xsink);
        krb5_free_keytab_entry_contents(ctx, &entry);
        if (*xsink) {
            return nullptr;
        }

        rv->push(info.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    cursor.close();
    return rv.release();
}

int QoreKrb5Keytab::removeEntry(const QoreKrb5Principal& principal, krb5_kvno kvno, krb5_enctype enctype,
        ExceptionSink* xsink) {
    if (!krb5_check_keytab_access(ctx, keytab, QSEC_WRITE, xsink, "removing keytab entry")) {
        return -1;
    }

    // the file that the module opened and checked, written in place (qore#7767)
    Krb5PinnedKeytab pinned(ctx);
    if (pinned.pin(keytab, QSEC_WRITE, false, xsink, "removing keytab entry")) {
        return -1;
    }
    krb5_keytab kt = pinned.use(keytab);

    krb5_keytab_entry entry;
    memset(&entry, 0, sizeof(entry));

    pinned.rewind();
    krb5_error_code rc = krb5_kt_get_entry(ctx, kt, principal.principal, kvno, enctype, &entry);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "looking up keytab entry for removal");
    }

    pinned.rewind();
    rc = krb5_kt_remove_entry(ctx, kt, &entry);
    krb5_free_keytab_entry_contents(ctx, &entry);
    if (rc) {
        return krb5_raise_exception(xsink, ctx, rc, "KRB5-KEYTAB-ERROR", "removing keytab entry");
    }

    return 0;
}

static void krb5_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    assert(!krb5_process_token_fork_reg);
    krb5ns.addConstant("GSS_MUTUAL_FLAG", (int64)GSS_C_MUTUAL_FLAG);
    krb5ns.addConstant("GSS_SEQUENCE_FLAG", (int64)GSS_C_SEQUENCE_FLAG);
    krb5ns.addConstant("GSS_INTEG_FLAG", (int64)GSS_C_INTEG_FLAG);
    krb5ns.addConstant("GSS_CONF_FLAG", (int64)GSS_C_CONF_FLAG);
    krb5ns.addConstant("GSS_DELEG_FLAG", (int64)GSS_C_DELEG_FLAG);
    krb5ns.addConstant("GSS_REPLAY_FLAG", (int64)GSS_C_REPLAY_FLAG);
    krb5ns.addConstant("GSS_ANON_FLAG", (int64)GSS_C_ANON_FLAG);
    krb5ns.addConstant("GSS_CHANNEL_BOUND_FLAG", (int64)GSS_C_CHANNEL_BOUND_FLAG);
    krb5ns.addConstant("GSS_DEFAULT_FLAGS",
        (int64)(GSS_C_MUTUAL_FLAG | GSS_C_SEQUENCE_FLAG | GSS_C_INTEG_FLAG));
    krb5ns.addConstant("GSS_CRED_USAGE_INITIATE", (int64)GSS_C_INITIATE);
    krb5ns.addConstant("GSS_CRED_USAGE_ACCEPT", (int64)GSS_C_ACCEPT);
    krb5ns.addConstant("GSS_CRED_USAGE_BOTH", (int64)GSS_C_BOTH);
    krb5ns.addConstant("GSS_AF_UNSPEC", (int64)GSS_C_AF_UNSPEC);
    krb5ns.addConstant("GSS_AF_INET", (int64)GSS_C_AF_INET);
    krb5ns.addConstant("GSS_AF_NULLADDR", (int64)GSS_C_AF_NULLADDR);
    krb5ns.addConstant("ENCTYPE_AES128_CTS_HMAC_SHA1_96", (int64)ENCTYPE_AES128_CTS_HMAC_SHA1_96);
    krb5ns.addConstant("ENCTYPE_AES256_CTS_HMAC_SHA1_96", (int64)ENCTYPE_AES256_CTS_HMAC_SHA1_96);
#ifdef ENCTYPE_AES128_CTS_HMAC_SHA256_128
    krb5ns.addConstant("ENCTYPE_AES128_CTS_HMAC_SHA256_128", (int64)ENCTYPE_AES128_CTS_HMAC_SHA256_128);
#endif
#ifdef ENCTYPE_AES256_CTS_HMAC_SHA384_192
    krb5ns.addConstant("ENCTYPE_AES256_CTS_HMAC_SHA384_192", (int64)ENCTYPE_AES256_CTS_HMAC_SHA384_192);
#endif

    hashdeclKrb5KeytabEntryInfo = init_hashdecl_Krb5KeytabEntryInfo(krb5ns);
    hashdeclKrb5CredentialsInfo = init_hashdecl_Krb5CredentialsInfo(krb5ns);
    hashdeclKrb5InitialCredentialsOptions = init_hashdecl_Krb5InitialCredentialsOptions(krb5ns);
    hashdeclGssAcceptorContextOptions = init_hashdecl_GssAcceptorContextOptions(krb5ns);
    hashdeclGssClientContextOptions = init_hashdecl_GssClientContextOptions(krb5ns);
    hashdeclGssStepInfo = init_hashdecl_GssStepInfo(krb5ns);
    hashdeclGssWrapInfo = init_hashdecl_GssWrapInfo(krb5ns);
    hashdeclGssUnwrapInfo = init_hashdecl_GssUnwrapInfo(krb5ns);
    hashdeclGssMicInfo = init_hashdecl_GssMicInfo(krb5ns);
    hashdeclGssMicVerifyInfo = init_hashdecl_GssMicVerifyInfo(krb5ns);
    hashdeclKrb5CredentialCacheInfo = init_hashdecl_Krb5CredentialCacheInfo(krb5ns);

    krb5ns.addSystemClass(initKrb5PrincipalClass(krb5ns));
    krb5ns.addSystemClass(initKrb5CredentialsClass(krb5ns));
    krb5ns.addSystemClass(initKrb5CredentialCacheClass(krb5ns));
    krb5ns.addSystemClass(initKrb5KeytabClass(krb5ns));
    krb5ns.addSystemClass(initKrb5ContextClass(krb5ns));
    krb5ns.addSystemClass(initGssCredentialClass(krb5ns));
    krb5ns.addSystemClass(initGssClientContextClass(krb5ns));
    krb5ns.addSystemClass(initGssAcceptorContextClass(krb5ns));

    // the last step: the delete function, which removes the registration, is not called if the initialization fails;
    // no lock belongs to the handler: the pointer is only set again in the child
    krb5_process_token_fork_reg = qore_register_fork_handler(QFR_MODULE_LEAF, "krb5_process_token", nullptr, nullptr,
        krb5_process_token_fork_child, nullptr);
    if (!krb5_process_token_fork_reg) {
        xsink.outOfMemory();
    }
}

static void krb5_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(krb5ns.copy());
}

static void krb5_module_delete() {
    qore_unregister_fork_handler(krb5_process_token_fork_reg);
    krb5_process_token_fork_reg = nullptr;
    // krb5ns is purged by the module manager after this function returns (see QoreModuleInfo::ns)
}
