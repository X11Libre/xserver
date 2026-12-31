/* SPDX-License-Identifier: MIT
 *
 * Copyright © 2007 Carl Worth
 * Copyright © 2009 Jeremy Huddleston, Julien Cristau, and Matthieu Herrb
 * Copyright © 2009-2010 Mikhail Gusarov
 * Copyright © 2012 Yaakov Selkowitz and Keith Packard
 * Copyright (c) 2025, Oracle and/or its affiliates.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#include <dix-config.h>

#include "os.h"
#include "os/xsha1.h"

#if defined(HAVE_SHA1_IN_LIBMD)  /* Use libmd for SHA1 */ \
	|| defined(HAVE_SHA1_IN_LIBC)   /* Use libc for SHA1 */

#if defined(__DragonFly__) || defined(__FreeBSD__)
#include <sha.h>
#define	SHA1End		SHA1_End
#define	SHA1File	SHA1_File
#define	SHA1Final	SHA1_Final
#define	SHA1Init	SHA1_Init
#define	SHA1Update	SHA1_Update
#else
#include <sha1.h>
#endif

void *
x_sha1_init(void)
{
    SHA1_CTX *ctx = calloc(1, sizeof(SHA1_CTX));
    if (!ctx)
        return NULL;
    SHA1Init(ctx);
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    SHA1_CTX *sha1_ctx = ctx;

    SHA1Update(sha1_ctx, data, size);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    SHA1_CTX *sha1_ctx = ctx;

    SHA1Final(result, sha1_ctx);
    free(sha1_ctx);
    return 1;
}

#elif defined(HAVE_SHA1_IN_COMMONCRYPTO)        /* Use CommonCrypto for SHA1 */

#include <CommonCrypto/CommonDigest.h>

void *
x_sha1_init(void)
{
    CC_SHA1_CTX *ctx = calloc(1, sizeof(CC_SHA1_CTX));

    if (!ctx)
        return NULL;
    CC_SHA1_Init(ctx);
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    CC_SHA1_CTX *sha1_ctx = ctx;

    CC_SHA1_Update(sha1_ctx, data, size);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    CC_SHA1_CTX *sha1_ctx = ctx;

    CC_SHA1_Final(result, sha1_ctx);
    free(sha1_ctx);
    return 1;
}

#elif defined(HAVE_SHA1_IN_CRYPTOAPI)        /* Use CryptoAPI for SHA1 */

#define WIN32_LEAN_AND_MEAN
#include <X11/Xwindows.h>
#include <wincrypt.h>

static HCRYPTPROV hProv;

void *
x_sha1_init(void)
{
    HCRYPTHASH *ctx = calloc(1, sizeof(HCRYPTHASH));

    if (!ctx)
        return NULL;
    CryptAcquireContext(&hProv, NULL, MS_DEF_PROV, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    CryptCreateHash(hProv, CALG_SHA1, 0, 0, ctx);
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    HCRYPTHASH *hHash = ctx;

    CryptHashData(*hHash, data, size, 0);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    HCRYPTHASH *hHash = ctx;
    DWORD len = 20;

    CryptGetHashParam(*hHash, HP_HASHVAL, result, &len, 0);
    CryptDestroyHash(*hHash);
    CryptReleaseContext(hProv, 0);
    free(ctx);
    return 1;
}

#elif defined(HAVE_SHA1_IN_LIBNETTLE)   /* Use libnettle for SHA1 */

#include <nettle/sha1.h>
#include <nettle/version.h>

void *
x_sha1_init(void)
{
    struct sha1_ctx *ctx = calloc(1, sizeof(struct sha1_ctx ));

    if (!ctx)
        return NULL;
    sha1_init(ctx);
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    sha1_update(ctx, size, data);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
#if NETTLE_VERSION_MAJOR < 4
    sha1_digest(ctx, 20, result);
#else
    sha1_digest(ctx, result);
#endif
    free(ctx);
    return 1;
}

#elif defined(HAVE_SHA1_IN_LIBGCRYPT)   /* Use libgcrypt for SHA1 */

#include <gcrypt.h>

void *
x_sha1_init(void)
{
    static int init;
    gcry_md_hd_t h;
    gcry_error_t err;

    if (!init) {
        if (!gcry_check_version(NULL))
            return NULL;
        gcry_control(GCRYCTL_DISABLE_SECMEM, 0);
        gcry_control(GCRYCTL_INITIALIZATION_FINISHED, 0);
        init = 1;
    }

    err = gcry_md_open(&h, GCRY_MD_SHA1, 0);
    if (err)
        return NULL;
    return h;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    gcry_md_hd_t h = ctx;

    gcry_md_write(h, data, size);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    gcry_md_hd_t h = ctx;

    memcpy(result, gcry_md_read(h, GCRY_MD_SHA1), 20);
    gcry_md_close(h);
    return 1;
}

#elif defined(HAVE_SHA1_IN_LIBSHA1)     /* Use libsha1 */

#include <libsha1.h>

void *
x_sha1_init(void)
{
    sha1_ctx *ctx = calloc(1, sizeof(sha1_ctx));

    if (!ctx)
        return NULL;
    sha1_begin(ctx);
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    sha1_hash(data, size, ctx);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    sha1_end(result, ctx);
    free(ctx);
    return 1;
}

#elif defined(HAVE_SHA1_IN_BUILTIN)

#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t state[5];
    uint64_t count;
    uint8_t buf[64];
} builtin_sha1_ctx;

static inline uint32_t
sha1_rol(uint32_t v, int bits)
{
    return (v << bits) | (v >> (32 - bits));
}

static void
sha1_transform(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80], a, b, c, d, e;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t) block[i * 4] << 24) |
               ((uint32_t) block[i * 4 + 1] << 16) |
               ((uint32_t) block[i * 4 + 2] << 8) |
               ((uint32_t) block[i * 4 + 3]);
    }
    for (; i < 80; i++)
        w[i] = sha1_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    a = state[0]; b = state[1]; c = state[2]; d = state[3]; e = state[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k, tmp;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999U;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        tmp = sha1_rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = sha1_rol(b, 30); b = a; a = tmp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

void *
x_sha1_init(void)
{
    builtin_sha1_ctx *ctx = malloc(sizeof(*ctx));
    if (!ctx)
        return NULL;
    ctx->state[0] = 0x67452301U;
    ctx->state[1] = 0xEFCDAB89U;
    ctx->state[2] = 0x98BADCFEU;
    ctx->state[3] = 0x10325476U;
    ctx->state[4] = 0xC3D2E1F0U;
    ctx->count = 0;
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    builtin_sha1_ctx *c = ctx;
    const uint8_t *p = data;
    size_t idx = (size_t) (c->count & 63);
    size_t n = (size_t) size;

    c->count += n;
    if (idx && idx + n >= 64) {
        size_t take = 64 - idx;
        memcpy(c->buf + idx, p, take);
        sha1_transform(c->state, c->buf);
        p += take;
        n -= take;
        idx = 0;
    }
    while (n >= 64) {
        sha1_transform(c->state, p);
        p += 64;
        n -= 64;
    }
    if (n)
        memcpy(c->buf + idx, p, n);
    return 1;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    builtin_sha1_ctx *c = ctx;
    uint64_t bitlen = c->count * 8;
    uint8_t pad = 0x80;
    uint8_t lenbuf[8];
    size_t idx = (size_t) (c->count & 63);
    size_t padlen = (idx < 56) ? (56 - idx) : (120 - idx);
    int i;

    x_sha1_update(c, &pad, 1);
    pad = 0;
    while (--padlen)
        x_sha1_update(c, &pad, 1);
    for (i = 0; i < 8; i++)
        lenbuf[i] = (uint8_t) (bitlen >> ((7 - i) * 8));
    x_sha1_update(c, lenbuf, 8);
    for (i = 0; i < 5; i++) {
        result[i * 4]     = (uint8_t) (c->state[i] >> 24);
        result[i * 4 + 1] = (uint8_t) (c->state[i] >> 16);
        result[i * 4 + 2] = (uint8_t) (c->state[i] >> 8);
        result[i * 4 + 3] = (uint8_t) (c->state[i]);
    }
    free(c);
    return 1;
}

#else                           /* Use OpenSSL's libcrypto */

#include <openssl/opensslv.h>
#if OPENSSL_VERSION_MAJOR >= 3
#define USE_EVP
#endif

#ifdef USE_EVP
#include <openssl/evp.h>
#else
#include <stddef.h>             /* buggy openssl/sha.h wants size_t */
#include <openssl/sha.h>
#endif

#ifdef USE_EVP
static EVP_MD *sha1 = NULL;
#endif

void *
x_sha1_init(void)
{
    int ret;
#ifdef USE_EVP
    EVP_MD_CTX *ctx;

    if (sha1 == NULL) {
        sha1 = EVP_MD_fetch(NULL, "SHA1", NULL);
        if (sha1 == NULL)
            return NULL;
    }
    ctx = EVP_MD_CTX_new();
    if (ctx == NULL)
        return NULL;
    ret = EVP_DigestInit_ex2(ctx, sha1, NULL);
    if (!ret) {
        EVP_MD_CTX_free(ctx);
        return NULL;
    }
#else
    SHA_CTX *ctx = calloc(1, sizeof(SHA_CTX));

    if (!ctx)
        return NULL;
    ret = SHA1_Init(ctx);
    if (!ret) {
        free(ctx);
        return NULL;
    }
#endif
    return ctx;
}

int
x_sha1_update(void *ctx, void *data, int size)
{
    int ret;
#ifdef USE_EVP
    EVP_MD_CTX *sha_ctx = ctx;

    ret = EVP_DigestUpdate(sha_ctx, data, size);
    if (!ret)
        EVP_MD_CTX_free(sha_ctx);
#else
    SHA_CTX *sha_ctx = ctx;

    ret = SHA1_Update(sha_ctx, data, size);
    if (!ret)
        free(sha_ctx);
#endif
    return ret;
}

int
x_sha1_final(void *ctx, unsigned char result[20])
{
    int ret;
#ifdef USE_EVP
    EVP_MD_CTX *sha_ctx = ctx;
    unsigned int result_len = 20; /* size of result buffer */

    ret = EVP_DigestFinal_ex(sha_ctx, result, &result_len);
    EVP_MD_CTX_free(sha_ctx);
#else
    SHA_CTX *sha_ctx = ctx;

    ret = SHA1_Final(result, sha_ctx);
    free(sha_ctx);
#endif
    return ret;
}

#endif
