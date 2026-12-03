# Password hashing and key derivation

Issue #2259.  `password_hash()`, `password_verify()`, `password_needs_rehash()`, `password_get_info()`,
`get_password_hash_algorithms()` and the raw KDFs `scrypt()`, `argon2id()` and `pbkdf2()` (all in `lib/ql_crypto.qpp`,
doxygen group `password_hashing`; `Option::HAVE_PASSWORD_HASH`).

## Files

- `lib/QorePasswordHash.cpp`, `include/qore/intern/QorePasswordHash.h`: parameters, caps, hash string encoding and
  parsing, the OpenSSL KDF calls, `QoreSecureBuffer`, the debug hook.
- `lib/QoreBcrypt.cpp`, `include/qore/intern/QoreBcrypt.h`: compiles the vendored bcrypt.
- `include/qore/intern/crypt_blowfish/crypt_blowfish.{c,h}`: Openwall crypt_blowfish 1.3, **unmodified** (version,
  URL, SHA-256 and signature key in `README-LICENSE`).  Do not edit these files; update them only from a new upstream
  release, verified against its signature.
- The enum `PasswordHashAlgorithm` and the hashdecls `PasswordHashOptions` and `PasswordHashInfo` are declared in
  `ql_crypto.qpp` and initialized in `StaticSystemNamespace::StaticSystemNamespace()` (`lib/QoreNamespace.cpp`);
  their pointers are `DLLLOCAL` (`QorePasswordHash.h`), so no public header changes.

## Primitives

No cryptographic primitive is implemented here: the code only validates parameters, encodes and parses strings, and
calls the primitives.

|!Algorithm|!Implementation
|Argon2id|OpenSSL `EVP_KDF` `ARGON2ID` (OpenSSL 3.2+): `pass`, `salt`, `iter`, `memcost`, `lanes`, `threads` = 1, `version` = 0x13 (raw `argon2id()` also `secret`, `ad`)
|scrypt|OpenSSL `EVP_KDF` `SCRYPT`: `n`, `r`, `p` and always `maxmem_bytes` (OpenSSL's default of 32 MiB is less than the default parameters need)
|PBKDF2|OpenSSL `EVP_KDF` `PBKDF2` with `SHA2-256` / `SHA2-512`
|bcrypt|vendored crypt_blowfish (`_crypt_blowfish_rn()`, `_crypt_gensalt_blowfish_rn()`)

The new code uses `EVP_KDF` without a pre-OpenSSL-3 path (the effective floor is OpenSSL 3.5, issue #8190).  The
Argon2 parameter names are string literals, so the code builds with OpenSSL 3.0 and 3.1, where `ARGON2ID` is then
reported unavailable at run time.

### Vendored bcrypt

`lib/QoreBcrypt.cpp` includes `crypt_blowfish.c` as C++ inside `namespace qore_crypt_blowfish { namespace { ... } }`:
internal linkage, so the functions are neither exported from libqore nor clash with a C library's functions of the
same names (musl and libxcrypt contain the same code).  `<string.h>` and `<errno.h>` are included first so that their
include guards keep them out of the namespace.  The file's macros are `#undef`ed after it, because in the
single-compilation-unit build the code after it would see them.  On 32-bit x86, `__i386__` is undefined around the
include so that the portable C code is used instead of `x86.S` (not vendored).  The wrapper keeps the caller's
`errno`.  crypt_blowfish runs its own self-test after every hash, which also overwrites the stack data of the
computation.

## Hash string formats

|!Algorithm|!Format|!Base64
|argon2id|`$argon2id$v=19$m=<kib>,t=<t>,p=<p>$<salt>$<hash>` (PHC)|standard, no padding
|scrypt|`$scrypt$ln=<log2 N>,r=<r>,p=<p>$<salt>$<hash>` (passlib)|standard, no padding
|bcrypt|`$2b$<cc>$<22 salt><31 hash>`; verifies `$2a$`, `$2b$`, `$2y$`|bcrypt's own
|pbkdf2-sha256/512|`$pbkdf2-sha256$<iterations>$<salt>$<hash>` (passlib only)|passlib "ab64": `.` for `+`, no padding

Parsing is strict: the parameters in their fixed order, decimal numbers of 1 - 10 digits without sign or leading zero,
only the alphabet's characters, no length of 4n + 1, zero trailing bits (canonical encoding), nothing after the hash,
printable ASCII only, at most 512 bytes.  bcrypt: exactly 60 characters, a two-digit cost, the canonical last
characters of the salt (2 significant bits) and of the hash (4 significant bits), so that the computed string can be
compared with the stored one.  `$2x$` (the output of the pre-2011 sign-extension bug), `argon2i`, `argon2d`, Argon2
versions other than 19 and unknown formats raise.  An exception message never repeats the hash string.

`$2a$` hashes are verified with crypt_blowfish's semantics (as PHP and libxcrypt do): for passwords with 8-bit
characters that the old sign-extension bug affected, `$2a$` has a countermeasure and differs from OpenBSD's `$2a$`
(crypt_blowfish's own test table has such cases).

## Parameters

The upper bounds are hard caps applied identically to the parameters given to `password_hash()` and
`password_needs_rehash()` and to the parameters parsed from a stored hash, **before** any computation, so that a
hostile hash string cannot make `password_verify()` (or `password_get_info()`) take more than roughly a minute of CPU
or 1 GiB of memory.  The lower bounds of a stored hash are the algorithms' own minimums (a stored hash with a short
salt or few PBKDF2 iterations still verifies, and `password_needs_rehash()` returns `True` for it); a stored hash's
key must have 16 bytes at least, so that a truncated hash cannot be matched by chance.  The worst case at the caps
(Argon2id m = 1 GiB, t = 64; bcrypt cost 20; 100M PBKDF2 iterations) is a minute or more of CPU per verification,
which the docs state; `password_get_info()` computes nothing and can check an untrusted hash string first.

|!Algorithm|!Parameter|!Default|!Hashing|!Stored hash
|argon2id|t / m (KiB) / p|2 / 19456 / 1|1-64 / 8p-1048576 / 1-16|same
|scrypt|ln / r / p|15 / 8 / 3|1-24, ln < 16r / 1-32 / 1-16; memory 128r(N+p+2) <= 1 GiB|same
|bcrypt|cost|12|4-20|4-20
|pbkdf2-sha256 / -sha512|iterations|600000 / 210000|1000-100000000|1-100000000
|all but bcrypt|salt bytes|16|16-64|0-64 (argon2id 8-64)
|all but bcrypt|key bytes|32 (sha512: 64)|16-64|16-64

The raw KDFs: `scrypt()` n a power of 2 in 2 - 2^24, r 1-32, p 1-16, key 1-1024, `max_memory` (default 1 GiB) checked
before the call and passed as `maxmem_bytes`; `argon2id()` as above, salt >= 8 bytes, key 4-1024; `pbkdf2()` at most
100,000,000 iterations.

`password_needs_rehash()` compares the algorithm and every option that applies to it (including the salt and key
lengths), not the bcrypt prefix.  An option that does not apply to the algorithm raises `PASSWORD-HASH-ERROR`.

## Semantics

- A string password is converted to UTF-8 (`QoreString::convertEncoding()`; the converted copy is cleansed), binary
  is used as is; no Unicode normalization.  The raw KDFs use string bytes as is, like `pbkdf2()` and `digest()`.
- bcrypt: `password_hash()` raises for a password over 72 bytes (UTF-8) or with a NUL byte; `password_verify()` uses
  the first 72 bytes (as bcrypt and PHP do) and raises for a NUL byte.
- `password_verify()` returns `False` for a wrong password and raises `PASSWORD-HASH-ERROR` for a malformed,
  unsupported or out-of-range hash string.
- Comparison: `CRYPTO_memcmp()` of the derived key with the decoded stored key (equal lengths by construction), or of
  the 60-character bcrypt strings.
- Salts: `RAND_bytes()`, 16 bytes by default (bcrypt: always 16).
- Secrets copied by the implementation (password copies, derived keys, decoded salts and hashes, bcrypt output) are
  held in `QoreSecureBuffer` (fixed size, `OPENSSL_cleanse()` in the destructor, never reallocated); the copy of a
  converted password string has a cleansing deleter, and the temporary copy of an inline short string is cleared.
  The raw KDFs copy their inputs into `QoreSecureBuffer`s: the 3-argument `q_get_data()` keeps an inline short
  string in one thread-local buffer, which the next call overwrites (it gave the salt's bytes as the password).
  The caller's value and the intermediate buffers of `QoreString::convertEncoding()` (it reallocates while it
  converts) cannot be cleared.

## Availability

Availability is a run-time property: an OpenSSL configuration with only the FIPS provider has PBKDF2 but not scrypt
or Argon2, and Argon2 needs OpenSSL 3.2.  `get_password_hash_algorithms()` lists the algorithms whose KDF (and digest)
can be fetched (bcrypt always); fetches are wrapped in `ERR_set_mark()`/`ERR_pop_to_mark()` so that no error is left
in the thread's OpenSSL error queue.  An unavailable algorithm raises `PASSWORD-HASH-UNAVAILABLE` in the helpers,
`SCRYPT-ERROR` / `ARGON2-ERROR` in the raw KDFs.  Parsing (`password_get_info()`, `password_needs_rehash()`) needs no
KDF.

The debug-only builtin `dbg_password_hash_set_unavailable(*list<string>)` makes algorithms unavailable as such a
configuration would (also `scrypt()` and `argon2id()`); `password-hash.qtest` tests the unavailable paths with it.

## Sandboxing and cancellation

- No functional domain (pure computation, like the other crypto functions).
- The derivations have no progress callback and cannot be interrupted.  `qore_check_cancel()` is called before each
  one (labels `"password hash derivation with <algorithm>"`, `"scrypt key derivation"`, `"argon2id key derivation"`),
  so a cancelled thread or a pending sandbox timeout does not start one; a request that arrives during one is seen
  at the next check point after it returns.  The caps bound the time.
- scrypt and Argon2 memory is allocated by OpenSSL; `ph_derive()` charges it to the calling sandbox's memory limit for
  the duration of the derivation with a `QoreSandboxMemoryReservation` (the memory that the parameters need:
  `ph_scrypt_memory()`, `memory_kib * 1024`), which refuses a derivation that does not fit with
  `SANDBOX-MEMORY-LIMIT` before it starts (issue #8191).

## Tests

`examples/test/qore/functions/password-hash.qtest`: RFC 7914 scrypt and RFC 9106 Argon2id vectors, the Argon2
reference implementation's Argon2id strings, passlib's scrypt and PBKDF2 strings, crypt_blowfish's and pyca/bcrypt's
bcrypt vectors (`$2a$`, `$2b$`, `$2y$`), PHP's bcrypt and Argon2id strings; round trips, defaults, options and their
bounds, the caps of stored hashes, malformed strings, encodings, availability (with the debug hook) and cancellation
before the derivation.  `crypto.qtest` checks the `pbkdf2()` cap.
