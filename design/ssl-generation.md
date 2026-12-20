# In-memory TLS identities (#9164)

SSLPrivateKey::generate defaults to EC P-256. SSLKeyOptions selects curve (P-256 or P-384)
or RSA bits (2048, 3072 or 4096). Ed25519 depends on the active provider.
SSLCertificate::createSelfSigned takes the subject key and SSLCertificateOptions.
A required subject maps short attribute names to UTF-8 strings. dns and ip list SANs.
validity_days defaults to 30. ca selects CA constraints. key_usage and extended_key_usage
select named purposes. Supplying both issuer_key and issuer_cert signs a leaf with
a matching CA authorized to sign certificates. Otherwise the subject signs itself.

Declare both option hashes in the class qpp files. Use EXTERNAL_INFO for fresh system
entropy and time so PO_NO_EXTERNAL_INFO blocks generation. Neither API opens a file,
launches a process or opens a network connection.

Use OpenSSL 3/4 EVP_PKEY_Q_keygen and X509 builders shared with the debugger.
Use random positive serials, typed SANs, fixed extension values and checked signing
(SHA-256 or Ed25519 with no digest). Keep temporary OpenSSL objects under RAII until
the Qore wrappers take ownership. Reject invalid options before returning any identity.

Exercise both TLS roles with a private trust store, wrong purpose, bad options,
multiple algorithms and sandbox restrictions. Check error paths under Valgrind.
