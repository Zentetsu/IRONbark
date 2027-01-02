/*
 * digest.c — SHA-256 and HMAC-SHA-256.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3. The names of the steps are those of FIPS 180-4 §6.2 and of RFC 2104.
 */
#include "digest/digest.h"

#include <string.h>

/** The place of the size of the message, at the end of the last block. */
#define SIZE_AT (IB_BRIDGE_DIGEST_BLOCK_SIZE - 8)

static const uint32_t INITIAL[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

/* ---- Helpers ---- */

static uint32_t rotate(uint32_t value, unsigned count) { return (value >> count) | (value << (32 - count)); }

/* Numbers are big-endian in SHA-256, whatever they are on the machine. */
static uint32_t get_word(const uint8_t* at) { return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | (uint32_t)at[3]; }

static void put_word(uint8_t* at, uint32_t value) {
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(value >> (24 - 8 * i));
}

/* Take one block into the state. */
static void compress(uint32_t state[8], const uint8_t block[IB_BRIDGE_DIGEST_BLOCK_SIZE]) {
    uint32_t w[64];
    uint32_t v[8]; /* a to h */

    for (int t = 0; t < 16; t++) w[t] = get_word(block + 4 * t);
    for (int t = 16; t < 64; t++) {
        uint32_t s0 = rotate(w[t - 15], 7) ^ rotate(w[t - 15], 18) ^ (w[t - 15] >> 3);
        uint32_t s1 = rotate(w[t - 2], 17) ^ rotate(w[t - 2], 19) ^ (w[t - 2] >> 10);
        w[t] = s1 + w[t - 7] + s0 + w[t - 16];
    }

    memcpy(v, state, sizeof(v));
    for (int t = 0; t < 64; t++) {
        uint32_t sum1 = rotate(v[4], 6) ^ rotate(v[4], 11) ^ rotate(v[4], 25);
        uint32_t choice = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + sum1 + choice + K[t] + w[t];
        uint32_t sum0 = rotate(v[0], 2) ^ rotate(v[0], 13) ^ rotate(v[0], 22);
        uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);

        memmove(v + 1, v, 7 * sizeof(v[0]));
        v[4] += t1;
        v[0] = t1 + sum0 + majority;
    }
    for (int i = 0; i < 8; i++) state[i] += v[i];

    /* The first block of an HMAC is made of the key. */
    ib_bridge_wipe(w, sizeof(w));
    ib_bridge_wipe(v, sizeof(v));
}

/* ---- Internal API ---- */

void ib_bridge_sha256_start(ib_bridge_sha256_t* digest) {
    *digest = (ib_bridge_sha256_t){0};
    memcpy(digest->state, INITIAL, sizeof(digest->state));
}

void ib_bridge_sha256_add(ib_bridge_sha256_t* digest, const void* bytes, size_t size) {
    const uint8_t* at = bytes;

    digest->size += size;
    while (size > 0) {
        size_t room = sizeof(digest->block) - digest->used;
        size_t count = size < room ? size : room;

        memcpy(digest->block + digest->used, at, count);
        digest->used += count;
        at += count;
        size -= count;
        if (digest->used < sizeof(digest->block)) return;

        compress(digest->state, digest->block);
        digest->used = 0;
    }
}

void ib_bridge_sha256_end(ib_bridge_sha256_t* digest, uint8_t result[IB_BRIDGE_DIGEST_SIZE]) {
    uint64_t bits = digest->size * 8;

    /* A bit at 1, zeros, then the size in bits at the end of a block: the next one when this one has no place for it. */
    digest->block[digest->used++] = 0x80;
    if (digest->used > SIZE_AT) {
        memset(digest->block + digest->used, 0, sizeof(digest->block) - digest->used);
        compress(digest->state, digest->block);
        digest->used = 0;
    }
    memset(digest->block + digest->used, 0, SIZE_AT - digest->used);
    put_word(digest->block + SIZE_AT, (uint32_t)(bits >> 32));
    put_word(digest->block + SIZE_AT + 4, (uint32_t)bits);
    compress(digest->state, digest->block);

    for (int i = 0; i < 8; i++) put_word(result + 4 * i, digest->state[i]);
    ib_bridge_wipe(digest, sizeof(*digest));
}

void ib_bridge_hmac_start(ib_bridge_hmac_t* hmac, const void* key, size_t key_size) {
    uint8_t* pad = hmac->pad;

    /* A key longer than a block is replaced by its digest. */
    *hmac = (ib_bridge_hmac_t){0};
    if (key_size > sizeof(hmac->pad)) {
        ib_bridge_sha256_start(&hmac->digest);
        ib_bridge_sha256_add(&hmac->digest, key, key_size);
        ib_bridge_sha256_end(&hmac->digest, pad);
    } else if (key_size > 0) {
        memcpy(pad, key, key_size);
    }

    for (size_t i = 0; i < sizeof(hmac->pad); i++) pad[i] ^= 0x36;
    ib_bridge_sha256_start(&hmac->digest);
    ib_bridge_sha256_add(&hmac->digest, pad, sizeof(hmac->pad));
}

void ib_bridge_hmac_add(ib_bridge_hmac_t* hmac, const void* bytes, size_t size) { ib_bridge_sha256_add(&hmac->digest, bytes, size); }

void ib_bridge_hmac_end(ib_bridge_hmac_t* hmac, uint8_t result[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t inner[IB_BRIDGE_DIGEST_SIZE];

    ib_bridge_sha256_end(&hmac->digest, inner);

    for (size_t i = 0; i < sizeof(hmac->pad); i++) hmac->pad[i] ^= 0x36 ^ 0x5c;
    ib_bridge_sha256_start(&hmac->digest);
    ib_bridge_sha256_add(&hmac->digest, hmac->pad, sizeof(hmac->pad));
    ib_bridge_sha256_add(&hmac->digest, inner, sizeof(inner));
    ib_bridge_sha256_end(&hmac->digest, result);

    ib_bridge_wipe(hmac, sizeof(*hmac));
    ib_bridge_wipe(inner, sizeof(inner));
}

void ib_bridge_hmac(const void* key, size_t key_size, const void* bytes, size_t size, uint8_t result[IB_BRIDGE_DIGEST_SIZE]) {
    ib_bridge_hmac_t hmac;

    ib_bridge_hmac_start(&hmac, key, key_size);
    ib_bridge_hmac_add(&hmac, bytes, size);
    ib_bridge_hmac_end(&hmac, result);
}

bool ib_bridge_digest_is_same(const uint8_t a[IB_BRIDGE_DIGEST_SIZE], const uint8_t b[IB_BRIDGE_DIGEST_SIZE]) {
    volatile uint8_t difference = 0;

    for (size_t i = 0; i < IB_BRIDGE_DIGEST_SIZE; i++) difference = (uint8_t)(difference | (a[i] ^ b[i]));
    return difference == 0;
}

void ib_bridge_wipe(void* bytes, size_t size) {
    volatile uint8_t* at = bytes;

    for (size_t i = 0; i < size; i++) at[i] = 0;
}
