/* Copyright (C) 2026 Qore Technologies, s.r.o.

   See run.sh.  The argument selects the case:
     encrypt, decrypt: valid calls, in which OpenSSL reads after its own table of offsets
     input:            the caller's input is one block shorter than the size that it gives
     own:              a read of 16 bytes after a heap block in this file
   The exit code is 0, 1 if a call failed, or 2 if OpenSSL does not have the cipher.
*/
#include <openssl/evp.h>
#include <emmintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the last call ends just before block 32, whose offset is the first that is not in the table */
#define SIZE (31 * 16)

static int run(const EVP_CIPHER *cipher, int encrypt, const unsigned char *in, unsigned char *out) {
    static const unsigned char key[16], iv[12];
    int len;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int ok = ctx && EVP_CipherInit_ex(ctx, cipher, NULL, key, iv, encrypt)
        && EVP_CipherUpdate(ctx, out, &len, in, 16)
        && EVP_CipherUpdate(ctx, out + 16, &len, in + 16, SIZE - 16);
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "encrypt";
    size_t size = strcmp(mode, "input") ? SIZE : SIZE - 16;
    unsigned char *in = calloc(1, size), *out = malloc(SIZE);
    EVP_CIPHER *cipher = EVP_CIPHER_fetch(NULL, "AES-128-OCB", NULL);
    int ok = in && out;

    if (!cipher) {
        printf("%s: AES-128-OCB is not available\n", OpenSSL_version(OPENSSL_VERSION));
        return 2;
    }

    if (ok && !strcmp(mode, "own")) {
        _mm_storeu_si128((__m128i *)out, _mm_loadu_si128((const __m128i *)(in + size)));
    } else if (ok) {
        ok = run(cipher, strcmp(mode, "decrypt") != 0, in, out);
    }
    printf("%s: %s: %s\n", OpenSSL_version(OPENSSL_VERSION), mode, ok ? "ok" : "failed");
    EVP_CIPHER_free(cipher);
    free(in);
    free(out);
    return !ok;
}
