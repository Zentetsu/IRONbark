/*
 * proof.h — how a bridge proves that it has the key of its group, without sending it, and signs its messages after that.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3.
 * Internal: not installed. No socket: the module link sends the proof and checks the one of the peer; the module
 * connection signs each message and checks those of the peer.
 */
#ifndef IB_BRIDGE_PROOF_H
#define IB_BRIDGE_PROOF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "digest/digest.h"
#include "wire/wire.h"

/* ---- Defines ---- */

/** The longest key, in bytes. */
#define IB_BRIDGE_KEY_MAX 256

/* ---- Types ---- */

/** One of the two bridges of a connection, as its HELLO tells it. */
typedef struct {
    uint64_t id;
    const uint8_t* challenge; /* IB_BRIDGE_WIRE_CHALLENGE_SIZE bytes */
} ib_bridge_side_t;

/** What signs the messages of one direction of one connection. Each of the two bridges has the same. */
typedef struct {
    uint8_t key[IB_BRIDGE_DIGEST_SIZE];
    uint64_t count; /* the messages signed, or checked, until now */
} ib_bridge_signer_t;

/* ---- Functions ---- */

/**
 * Make the proof that one bridge gives to another.
 * @param key The key of the group.
 * @param key_size Its size.
 * @param prover The bridge that gives the proof.
 * @param verifier The bridge that checks it.
 * @param group The name of their group; valid.
 * @param proof Where it goes.
 */
void ib_bridge_proof(const uint8_t* key, size_t key_size, const ib_bridge_side_t* prover, const ib_bridge_side_t* verifier, const char* group, uint8_t proof[IB_BRIDGE_DIGEST_SIZE]);

/**
 * Make what signs the messages of a connection, from the key and the two HELLOs. Nothing of the key is left in the memory used.
 * @param key The key of the group.
 * @param key_size Its size.
 * @param ourself This bridge.
 * @param other The bridge at the other end; its id is not the one of this bridge.
 * @param group The name of their group; valid.
 * @param sent What signs the messages that this bridge sends.
 * @param received What signs those of the other bridge.
 */
void ib_bridge_signers(const uint8_t* key, size_t key_size, const ib_bridge_side_t* ourself, const ib_bridge_side_t* other, const char* group, ib_bridge_signer_t* sent, ib_bridge_signer_t* received);

/**
 * Sign the next message of a direction, and count it. The message is given in two parts, so that a large one is not copied.
 * @param signer The direction.
 * @param head The start of the message: its type and its length, at least.
 * @param head_size Its size.
 * @param body The rest; NULL for none.
 * @param body_size Its size.
 * @param signature Where it goes.
 */
void ib_bridge_sign(ib_bridge_signer_t* signer, const void* head, size_t head_size, const void* body, size_t body_size, uint8_t signature[IB_BRIDGE_DIGEST_SIZE]);

/**
 * Check the signature of the next message of a direction, in a time that does not say where it is wrong, and count it.
 * @param signer The direction.
 * @param bytes The message, from its type to the end of its content.
 * @param size Its size.
 * @param signature The signature that came with it.
 * @return false when it is wrong: the connection is to close, for no later message can be checked.
 */
bool ib_bridge_signature_is_right(ib_bridge_signer_t* signer, const void* bytes, size_t size, const uint8_t signature[IB_BRIDGE_DIGEST_SIZE]);

#endif /* IB_BRIDGE_PROOF_H */
