/*
    QoreSSLCertificate.cpp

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
#include "qore/intern/QC_SSLCertificate.h"
#include "qore/intern/QoreSSLIntern.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreOpenSSLErrorScope.h"

#include <memory>
#include "qore/intern/QC_SSLPrivateKey.h"
#include <openssl/x509v3.h>
#include <openssl/pem.h>
#include <set>
#include <arpa/inet.h>
#include <ctime>

QoreSSLCertificate::~QoreSSLCertificate() {
    delete priv;
}

QoreSSLCertificate::QoreSSLCertificate(X509* c) : priv(new qore_sslcert_private(c)) {
}

QoreSSLCertificate::QoreSSLCertificate(const BinaryNode* bin, ExceptionSink* xsink)
        : priv(new qore_sslcert_private(0)) {
    QoreOpenSSLErrorClearer err_clearer;
    const unsigned char* p = (const unsigned char*)bin->getPtr();
    priv->cert = d2i_X509(0, &p, (int)bin->size());
    if (!priv->cert) {
        unsigned long e = ERR_get_error();
        char buf[256];
        ERR_error_string_n(e, buf, sizeof(buf));
        xsink->raiseException("SSLCERTIFICATE-CONSTRUCTOR-ERROR", "%s", buf);
    }
}

// DEPRECATED constructor
QoreSSLCertificate::QoreSSLCertificate(const char* fn, ExceptionSink* xsink) : priv(new qore_sslcert_private(0)) {
    FILE* fp = qore_fopen_internal(fn, "r");
    if (!fp) {
        xsink->raiseErrnoException("SSLCERTIFICATE-CONSTRUCTOR-ERROR", errno, "'%s'", fn);
        return;
    }

    QoreOpenSSLErrorScope err_scope;
    PEM_read_X509(fp, &priv->cert, 0, 0);
    fclose(fp);
    if (!priv->cert) {
        xsink->raiseException("SSLCERTIFICATE-CONSTRUCTOR-ERROR", "error parsing certificate file '%s'", fn);
    }
}

QoreSSLCertificate::QoreSSLCertificate(const QoreString* str, ExceptionSink* xsink) : priv(new qore_sslcert_private(0)) {
    TempEncodingHelper tstr(str, QCS_DEFAULT, xsink);
    if (*xsink) {
        return;
    }

    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO mbio(*tstr);
    PEM_read_bio_X509(mbio.getBIO(), &priv->cert, 0, 0);
    if (!priv->cert) {
        xsink->raiseException("SSLCERTIFICATE-CONSTRUCTOR-ERROR", "error parsing certificate PEM string");
        return;
    }
    while (true) {
        X509* cert = PEM_read_bio_X509(mbio.getBIO(), nullptr, 0, 0);
        if (cert) {
            priv->addCert(cert);
            continue;
        }
        // the end of the text is reported as an error as well: there is no other block
        unsigned long err = ERR_peek_last_error();
        if (ERR_GET_LIB(err) != ERR_LIB_PEM || ERR_GET_REASON(err) != PEM_R_NO_START_LINE) {
            xsink->raiseException("SSLCERTIFICATE-CONSTRUCTOR-ERROR",
                "error parsing the PEM string after certificate %zu", priv->chain.size() + 1);
        }
        return;
    }
}

QoreSSLCertificate::operator bool() const { return (bool)priv->cert; }

QoreValue qore_ssl_certificate_ops::doPurposeValueImpl(QoreSSLCertificate* b, int id, int ca) {
   int rc = X509_check_purpose(b->priv->cert, id, ca);
   if (rc == 1)
      return true;

   if (!rc)
      return false;

   return rc;
}

X509* QoreSSLCertificate::getData() const {
   return priv->cert;
}

QoreStringNode* QoreSSLCertificate::getPEM(ExceptionSink* xsink) const {
    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO b;

    if (!b.writePEMX509(priv->cert)) {
        xsink->raiseException("X509-ERROR", "could not create PEM string from X.509 certificate data");
        return nullptr;
    }

    return b.getAsString();
}

BinaryNode* QoreSSLCertificate::getDER(ExceptionSink* xsink) const {
    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO bio;
    if (i2d_X509_bio(*bio, priv->cert) <= 0) {
        xsink->raiseException("X509-ERROR", "could not create DER binary from X.509 certificate data");
        return nullptr;
    }
    return bio.getAsBinary();
}

// OpenSSL 4 returns the subject and issuer names as const; X509_NAME_to_hash() only reads them
QoreHashNode* QoreSSLCertificate::getSubjectHash() const {
    return X509_NAME_to_hash(const_cast<X509_NAME*>(X509_get_subject_name(priv->cert)));
}

QoreHashNode* QoreSSLCertificate::getIssuerHash() const {
    return X509_NAME_to_hash(const_cast<X509_NAME*>(X509_get_issuer_name(priv->cert)));
}

int64 QoreSSLCertificate::getSerialNumber() const {
    return (int64)ASN1_INTEGER_get(X509_get_serialNumber(priv->cert));
}

QoreStringNode* QoreSSLCertificate::getSerialNumberHex(ExceptionSink* xsink) const {
    QoreOpenSSLErrorScope err_scope;
    std::unique_ptr<BIGNUM, decltype(&BN_free)> serial(
        ASN1_INTEGER_to_BN(X509_get_serialNumber(priv->cert), nullptr), BN_free);
    if (!serial) {
        xsink->raiseException("SSLCERTIFICATE-SERIAL-ERROR", "cannot convert the certificate serial number");
        return nullptr;
    }
    auto free_hex = [](char* str) { OPENSSL_free(str); };
    std::unique_ptr<char, decltype(free_hex)> hex(BN_bn2hex(serial.get()), free_hex);
    if (!hex) {
        xsink->raiseException("SSLCERTIFICATE-SERIAL-ERROR", "cannot encode the certificate serial number");
        return nullptr;
    }
    return new QoreStringNode(hex.get());
}

int64 QoreSSLCertificate::getVersion() const {
    return (int64)(X509_get_version(priv->cert) + 1);
}

DateTimeNode* QoreSSLCertificate::getNotBeforeDate() const {
    return ASN1_TIME_to_DateTime(X509_get_notBefore(priv->cert));
}

DateTimeNode* QoreSSLCertificate::getNotAfterDate() const {
    return ASN1_TIME_to_DateTime(X509_get_notAfter(priv->cert));
}

QoreStringNode* QoreSSLCertificate::getSignatureType() const {
    return ASN1_OBJECT_to_QoreStringNode(priv->getAlgorithm());
}

BinaryNode* QoreSSLCertificate::getSignature() const {
    return priv->getBinary();
}

QoreStringNode* QoreSSLCertificate::getPublicKeyAlgorithm() const {
    return priv->getPublicKeyAlgorithm();
}

// returns the public key for the certificate in DER format
BinaryNode* QoreSSLCertificate::getPublicKey() const {
    QoreOpenSSLErrorScope err_scope;
    EVP_PKEY* key = priv->getPublicKey();
    if (!key)
        return nullptr;

    int size = i2d_PUBKEY(key, 0);
    //printd(5, "QoreSSLCertificate::getPublicKey() public key size=%d\n", size);
    unsigned char* buf = 0;
    i2d_PUBKEY(key, &buf);
    if (!buf)
        return nullptr;

    return new BinaryNode(buf, size);
}

QoreHashNode* QoreSSLCertificate::getPurposeHash() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    QoreString tstr;
    for (int i = 0; i < X509_PURPOSE_get_count(); i++) {
        X509_PURPOSE* pt = X509_PURPOSE_get0(i);

        int id = X509_PURPOSE_get_id(pt);
        const char* name,* nameca;
        switch (id) {
            case X509_PURPOSE_SSL_CLIENT:
                name = "SSLclient";
                nameca = "SSLclientCA";
                break;
            case X509_PURPOSE_SSL_SERVER:
                name = "SSLserver";
                nameca = "SSLserverCA";
                break;
            case X509_PURPOSE_NS_SSL_SERVER:
                name = "netscapeSSLserver";
                nameca = "netscapeSSLserverCA";
                break;
            case X509_PURPOSE_SMIME_SIGN:
                name = "SMIMEsigning";
                nameca = "SMIMEsigningCA";
                break;
            case X509_PURPOSE_SMIME_ENCRYPT:
                name = "SMIMEencryption";
                nameca = "SMIMEencryptionCA";
                break;
            case X509_PURPOSE_CRL_SIGN:
                name = "CRLsigning";
                nameca = "CRLsigningCA";
                break;
            case X509_PURPOSE_ANY:
                name = "anyPurpose";
                nameca = "anyPurposeCA";
                break;
            case X509_PURPOSE_OCSP_HELPER:
                name = "OCSPhelper";
                nameca = "OCSPhelperCA";
                break;
            default:
                name = X509_PURPOSE_get0_name(pt);
                tstr.clear();
                tstr.concat(name);
                tstr.concat("CA");
                nameca = (char* )tstr.getBuffer();
                break;
        }

        // get non-CA value
        h->setKeyValue(name, qore_ssl_certificate_ops(this).doPurposeValue(id, 0), nullptr);
        // get CA value
        h->setKeyValue(nameca, qore_ssl_certificate_ops(this).doPurposeValue(id, 1), nullptr);
    }
    return h.release();
}

QoreHashNode* QoreSSLCertificate::getInfo() const {
    ReferenceHolder<DateTimeNode> not_before(getNotBeforeDate(), nullptr);
    if (!not_before) {
        return nullptr;
    }
    ReferenceHolder<DateTimeNode> not_after(getNotAfterDate(), nullptr);
    if (!not_after) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    // get version
    h->setKeyValue("version", getVersion(), nullptr);
    // get serial number
    h->setKeyValue("serialNumber", getSerialNumber(), nullptr);
    // do subject
    h->setKeyValue("subject", getSubjectHash(), nullptr);
    // do issuer
    h->setKeyValue("issuer", getIssuerHash(), nullptr);
    // get purposes
    h->setKeyValue("purposes", getPurposeHash(), nullptr);
    // get not before date
    h->setKeyValue("notBefore", not_before.release(), nullptr);
    // get not after date
    h->setKeyValue("notAfter", not_after.release(), nullptr);
    // get signature type
    h->setKeyValue("signatureType", getSignatureType(), nullptr);
    // get signature
    //h->setKeyValue("signature", getSignature(), nullptr);
    // get public key
    //h->setKeyValue("publicKey", getPublicKey(), nullptr);

    return h.release();
}

QoreSSLCertificate* QoreSSLCertificate::certRefSelf() const {
    const_cast<QoreSSLCertificate*>(this)->ref();
    return const_cast<QoreSSLCertificate*>(this);
}

// Validate DNS labels before encoding them as IA5String. Allow a wildcard only as the first whole label.
static bool ssl_valid_dns(const std::string& name) {
    if (name.empty() || name.size() > 253 || name.back() == '.') {
        return false;
    }
    for (size_t pos = name.compare(0, 2, "*.") ? 0 : 2; pos < name.size();) {
        size_t end = std::min(name.find('.', pos), name.size());
        if (pos == end || end - pos > 63 || name[pos] == '-' || name[end - 1] == '-'
                || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-", pos) < end) {
            return false;
        }
        pos = end + 1;
    }
    return true;
}

static bool ssl_add_names(X509* cert, const QoreHashNode& opts, ExceptionSink* xsink) {
    std::unique_ptr<GENERAL_NAMES, decltype(&GENERAL_NAMES_free)> names(GENERAL_NAMES_new(), GENERAL_NAMES_free);
    if (!names) {
        return false;
    }
    for (bool ip : {false, true}) {
        const char* key = ip ? "ip" : "dns";
        QoreCheckedValueHolder holder(xsink);
        auto list = holder.resolveOrNothing<const QoreListNode>(opts.getKeyValue(key), "SSLCERTIFICATE-CREATE-ERROR",
            "option '%s'", key);
        if (*xsink) {
            return false;
        }
        if (!list) {
            continue;
        }
        ConstListIterator it(list);
        while (it.next()) {
            QoreStringDataHelper str(it.getValue());
            std::string value(str.c_str(), str.size());
            std::unique_ptr<GENERAL_NAME, decltype(&GENERAL_NAME_free)> name(GENERAL_NAME_new(), GENERAL_NAME_free);
            if (!name || value.empty() || value.find('\0') != std::string::npos) {
                return false;
            }
            if (ip) {
                unsigned char bytes[16];
                int family = value.find(':') == std::string::npos ? AF_INET : AF_INET6;
                if (inet_pton(family, value.c_str(), bytes) != 1) {
                    return false;
                }
                auto address = ASN1_OCTET_STRING_new();
                if (!address) {
                    return false;
                }
                GENERAL_NAME_set0_value(name.get(), GEN_IPADD, address);
                if (!ASN1_OCTET_STRING_set(address, bytes, family == AF_INET ? 4 : 16)) {
                    return false;
                }
            } else {
                if (!ssl_valid_dns(value)) {
                    return false;
                }
                auto dns = ASN1_IA5STRING_new();
                if (!dns) {
                    return false;
                }
                GENERAL_NAME_set0_value(name.get(), GEN_DNS, dns);
                if (!ASN1_STRING_set(dns, value.data(), value.size())) {
                    return false;
                }
            }
            if (!sk_GENERAL_NAME_push(names.get(), name.get())) {
                return false;
            }
            name.release();
        }
    }
    return !sk_GENERAL_NAME_num(names.get())
        || X509_add1_ext_i2d(cert, NID_subject_alt_name, names.get(), 0, 0) == 1;
}

// Only fixed values and allowlisted usage names go through OpenSSL's extension configuration parser.
static bool ssl_add_extension(X509* cert, int nid, const char* value, X509V3_CTX* ctx = nullptr) {
    std::unique_ptr<X509_EXTENSION, decltype(&X509_EXTENSION_free)> ext(
        X509V3_EXT_nconf_nid(nullptr, ctx, nid, value), X509_EXTENSION_free);
    return ext && X509_add_ext(cert, ext.get(), -1);
}

static bool ssl_add_usage(X509* cert, const QoreListNode* list, bool extended, bool ca, bool rsa) {
    if (!list) {
        return extended || ssl_add_extension(cert, NID_key_usage,
            ca ? "critical,keyCertSign,cRLSign" : "critical,digitalSignature");
    }
    std::set<std::string> seen;
    std::string value = extended ? "" : "critical";
    ConstListIterator it(list);
    while (it.next()) {
        QoreStringDataHelper str(it.getValue());
        std::string usage(str.c_str(), str.size());
        bool valid = extended ? (usage == "serverAuth" || usage == "clientAuth")
            : (usage == "digitalSignature" || (rsa && usage == "keyEncipherment")
                || (ca && (usage == "keyCertSign" || usage == "cRLSign")));
        if (!valid || !seen.insert(usage).second) {
            return false;
        }
        if (!value.empty()) {
            value += ',';
        }
        value += usage;
    }
    return !seen.empty() && (extended || !ca || seen.count("keyCertSign"))
        && ssl_add_extension(cert, extended ? NID_ext_key_usage : NID_key_usage, value.c_str());
}

// The debugger's loopback peer passes no options and needs only a one-hour localhost certificate.
X509* qore_create_certificate(EVP_PKEY* key, const QoreHashNode* opts, ExceptionSink* xsink) {
    QoreOpenSSLErrorScope err_scope;
    auto fail = [xsink](const char* reason) -> X509* {
        if (xsink && !*xsink) {
            xsink->raiseException("SSLCERTIFICATE-CREATE-ERROR", "%s", reason);
        }
        return nullptr;
    };
    bool ca = opts && opts->getKeyValue("ca").getAsBool();
    QoreValue days = opts ? opts->getKeyValue("validity_days") : QoreValue();
    int64 lifetime = days.isNothing() ? 30 : days.getAsBigInt();
    if (lifetime < 1 || lifetime > 3650) {
        return fail("validity_days must be between 1 and 3650");
    }
    // the options come from the caller: a member can be a weak reference (qore#9759)
    QoreCheckedValueHolder ik_holder(xsink);
    QoreCheckedValueHolder ic_holder(xsink);
    auto ik = opts ? ik_holder.resolveOrNothing<const QoreObject>(opts->getKeyValue("issuer_key"),
        "SSLCERTIFICATE-CREATE-ERROR", "option 'issuer_key'") : nullptr;
    if (xsink && *xsink) {
        return nullptr;
    }
    auto ic = opts ? ic_holder.resolveOrNothing<const QoreObject>(opts->getKeyValue("issuer_cert"),
        "SSLCERTIFICATE-CREATE-ERROR", "option 'issuer_cert'") : nullptr;
    if (xsink && *xsink) {
        return nullptr;
    }
    if (!!ik != !!ic || (ca && ik)) {
        return fail("issuer_key and issuer_cert must be supplied together for a leaf");
    }
    SimpleRefHolder<QoreSSLPrivateKey> issuer_key(ik ? static_cast<QoreSSLPrivateKey*>(
        const_cast<QoreObject*>(ik)->getReferencedPrivateData(CID_SSLPRIVATEKEY, xsink)) : nullptr);
    SimpleRefHolder<QoreSSLCertificate> issuer_cert(ic ? static_cast<QoreSSLCertificate*>(
        const_cast<QoreObject*>(ic)->getReferencedPrivateData(CID_SSLCERTIFICATE, xsink)) : nullptr);
    if (ik && (!issuer_key || !issuer_cert)) {
        return fail("invalid issuer objects");
    }
    EVP_PKEY* signer = ik ? issuer_key->getData() : key;
    X509* issuer = ic ? issuer_cert->getData() : nullptr;
    if (issuer && (X509_check_ca(issuer) != 1 || !X509_check_private_key(issuer, signer)
            || !(X509_get_key_usage(issuer) & KU_KEY_CERT_SIGN))) {
        return fail("issuer must be a CA with a matching signing key");
    }
    std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
    X509* x = cert.get();
    time_t now = std::time(nullptr);
    std::unique_ptr<BIGNUM, decltype(&BN_free)> serial(BN_new(), BN_free);
    if (!x || !serial || !BN_rand(serial.get(), 159, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY)
            || !BN_to_ASN1_INTEGER(serial.get(), X509_get_serialNumber(x))
            || !X509_set_version(x, 2) || !X509_set_pubkey(x, key)
            || !X509_time_adj_ex(X509_getm_notBefore(x), 0, 0, &now)
            || !X509_time_adj_ex(X509_getm_notAfter(x), opts ? static_cast<int>(lifetime) : 0, opts ? 0 : 3600, &now)) {
        return fail("cannot initialize certificate");
    }
    // OpenSSL 4 exposes the certificate's subject as read-only. Build our own name for both callers.
    std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)> name(X509_NAME_new(), X509_NAME_free);
    if (!name) {
        return fail("cannot allocate subject name");
    }
    if (opts) {
        QoreCheckedValueHolder subject_holder(xsink);
        auto subject = subject_holder.resolveOrNothing<const QoreHashNode>(opts->getKeyValue("subject"),
            "SSLCERTIFICATE-CREATE-ERROR", "option 'subject'");
        if (*xsink) {
            return nullptr;
        }
        if (!subject || !subject->size()) {
            return fail("subject must be a nonempty distinguished name");
        }
        ConstHashIterator it(subject);
        while (it.next()) {
            QoreStringValueHelper text(it.get(), QCS_UTF8, xsink);
            int nid = OBJ_sn2nid(it.getKey());
            if (!text || !text->size() || text->size() > INT_MAX || strlen(text->c_str()) != text->size()
                    || nid == NID_undef || !X509_NAME_add_entry_by_NID(name.get(), nid, MBSTRING_UTF8,
                        reinterpret_cast<const unsigned char*>(text->c_str()), text->size(), -1, 0)) {
                return fail("invalid subject attribute or value");
            }
        }
        if (!ssl_add_names(x, *opts, xsink)) {
            return fail("invalid DNS or IP subject alternative name");
        }
    } else if (!X509_NAME_add_entry_by_NID(name.get(), NID_commonName, MBSTRING_ASC,
            reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0)) {
        return nullptr;
    }
    if (!X509_set_subject_name(x, name.get())) {
        return fail("cannot set subject name");
    }
    if (!X509_set_issuer_name(x, issuer ? X509_get_subject_name(issuer) : name.get())
            || !ssl_add_extension(x, NID_basic_constraints, ca ? "critical,CA:TRUE" : "critical,CA:FALSE")) {
        return fail("cannot set issuer or basic constraints");
    }
    if (opts) {
        QoreCheckedValueHolder usage_holder(xsink);
        for (bool extended : {false, true}) {
            const char* usage_key = extended ? "extended_key_usage" : "key_usage";
            auto usage = usage_holder.resolveOrNothing<const QoreListNode>(opts->getKeyValue(usage_key),
                "SSLCERTIFICATE-CREATE-ERROR", "option '%s'", usage_key);
            if (*xsink) {
                return nullptr;
            }
            if (!ssl_add_usage(x, usage, extended, ca, !extended && EVP_PKEY_is_a(key, "RSA"))) {
                return fail("invalid, duplicate or incompatible key_usage or extended_key_usage");
            }
        }
    }
    // A CA needs a subject key identifier. Select it on issued leaves, falling back to
    // issuer name and serial when an imported CA has no subject key identifier.
    X509V3_CTX ctx{};
    X509V3_set_ctx(&ctx, issuer ? issuer : x, x, nullptr, nullptr, 0);
    if ((ca && !ssl_add_extension(x, NID_subject_key_identifier, "hash", &ctx))
            || (issuer && !ssl_add_extension(x, NID_authority_key_identifier, "keyid,issuer", &ctx))) {
        return fail("cannot set certificate key identifiers");
    }
    if (!X509_sign(x, signer, EVP_PKEY_is_a(signer, "ED25519") ? nullptr : EVP_sha256())) {
        return fail("cannot sign certificate");
    }
    return cert.release();
}
