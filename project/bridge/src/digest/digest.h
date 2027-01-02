/*
 * digest.h — SHA-256 (FIPS 180-4) and HMAC-SHA-256 (RFC 2104): what the proof of the key of a group, and the signatures of
 * the messages, are made with.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3.
 * Internal: not installed. Plain C11, no call to the system, the same result on every machine.
 */
#ifndef IB_BRIDGE_DIGEST_H
#define IB_BRIDGE_DIGEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Defines ---- */

/** The bytes of a digest. */
#define IB_BRIDGE_DIGEST_SIZE 32
/** The bytes that SHA-256 works on at a time. */
#define IB_BRIDGE_DIGEST_BLOCK_SIZE 64

/* ---- Types ---- */

/** A digest in progress. */
typedef struct {
    uint32_t state[8];
    uint64_t size; /* the bytes given since the start */
    uint8_t block[IB_BRIDGE_DIGEST_BLOCK_SIZE];
    size_t used; /* the bytes of block that wait for the others */
} ib_bridge_sha256_t;

/** An HMAC in progress. */
typedef struct {
    ib_bridge_sha256_t digest;
    uint8_t pad[IB_BRIDGE_DIGEST_BLOCK_SIZE]; /* made of the key */
} ib_bridge_hmac_t;

/* ---- Functions ---- */

/** Start a digest. */
void ib_bridge_sha256_start(ib_bridge_sha256_t* digest);

/** Add bytes to a digest; NULL is accepted when size is 0. */
void ib_bridge_sha256_add(ib_bridge_sha256_t* digest, const void* bytes, size_t size);

/** Give the result, and wipe the digest: it is started again before it is used again. */
void ib_bridge_sha256_end(ib_bridge_sha256_t* digest, uint8_t result[IB_BRIDGE_DIGEST_SIZE]);

/** Start an HMAC-SHA-256 with a key of any size. */
void ib_bridge_hmac_start(ib_bridge_hmac_t* hmac, const void* key, size_t key_size);

/** Add bytes to an HMAC; NULL is accepted when size is 0. */
void ib_bridge_hmac_add(ib_bridge_hmac_t* hmac, const void* bytes, size_t size);

/** Give the result, and wipe the HMAC: it is started again before it is used again. */
void ib_bridge_hmac_end(ib_bridge_hmac_t* hmac, uint8_t result[IB_BRIDGE_DIGEST_SIZE]);

/**
 * HMAC-SHA-256 of some bytes with a key, at once. Nothing of the key is left in the memory used.
 * @param key The key.
 * @param key_size Its size; any.
 * @param bytes The bytes.
 * @param size How many.
 * @param result Where it goes.
 */
void ib_bridge_hmac(const void* key, size_t key_size, const void* bytes, size_t size, uint8_t result[IB_BRIDGE_DIGEST_SIZE]);

/** Tell whether two digests are the same, in a time that does not say where they differ. */
bool ib_bridge_digest_is_same(const uint8_t a[IB_BRIDGE_DIGEST_SIZE], const uint8_t b[IB_BRIDGE_DIGEST_SIZE]);

/** Write zeros over a secret; a compiler does not leave it out, as it may a memset before the end of a variable. */
void ib_bridge_wipe(void* bytes, size_t size);

#endif /* IB_BRIDGE_DIGEST_H */
