/*
 * proof.c — how a bridge proves that it has the key of its group, and how it signs its messages after that.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3.
 *
 * The proof is HMAC-SHA-256, with the key, of: a label, the challenge that the prover received, the challenge that it
 * sent, its id, the id of the other bridge, the name of the group.
 *
 * Why a proof that was heard is of no use to who has not the key:
 *   - replay: the verifier draws 32 random bytes for each connection and the proof holds them, so one given on an earlier
 *     connection is wrong on this one;
 *   - reflection: to be taken by a bridge V, a proof must hold the id of the peer first and the id of V second. All that V
 *     can be made to compute, on any connection and for any challenge, has the id of V first. A peer that says it has the
 *     id of V itself is refused at its HELLO. So nothing that V gives can be sent back to V;
 *   - another use: the label says what these bytes are. Every part but the last has a fixed size, and the last starts with
 *     its length: two different sets of parts never give the same bytes.
 *
 * A relay, a machine that gives each of two bridges the HELLO and the PROOF of the other, is not stopped by the proof, and is
 * taken by each for the other. What it can do then is little, for every message that follows is signed.
 *
 * The signatures. Nothing secret is sent for them: each bridge makes the same from the key and the two HELLOs.
 *
 *     secret     HMAC(key, label, the challenges, the ids, the group), the bridge with the smaller id first
 *     direction  HMAC(secret, label, the id of the bridge that sends, the id of the one that receives)
 *     signature  HMAC(direction, the number of the message in this direction, the message)
 *
 * The secret is the one of this connection only: each bridge drew one of the two challenges for it. A relay sees all that
 * is hashed, but has not the key. So what it does to the messages is seen:
 *   - changed or made: the signature of other bytes can't be made without the key of the direction;
 *   - given again, left out, or in another order: each side counts the messages, so the number is not the one that was signed;
 *   - from another connection: another secret;
 *   - sent back to its author: another direction, as the two ids differ.
 * The number has a fixed size and the message starts with its type and its length: two different sets never give the same
 * bytes. The labels keep apart the three uses of the key.
 *
 * What is left to a relay: to read the messages, which are in clear, to delay them, and to cut the connection.
 */
#include "proof/proof.h"

#include <string.h>

static const char LABEL[] = "IRONBark bridge proof";
#define LABEL_SIZE (sizeof(LABEL) - 1)
static const char SECRET_LABEL[] = "IRONBark bridge secret";
#define SECRET_LABEL_SIZE (sizeof(SECRET_LABEL) - 1)
static const char DIRECTION_LABEL[] = "IRONBark bridge direction";
#define DIRECTION_LABEL_SIZE (sizeof(DIRECTION_LABEL) - 1)

/* ---- Helpers ---- */

static uint8_t* put(uint8_t* at, const void* bytes, size_t size) {
    memcpy(at, bytes, size);
    return at + size;
}

static uint8_t* put_number(uint8_t* at, uint64_t value) {
    for (int i = 0; i < 8; i++) *at++ = (uint8_t)(value >> (8 * i));
    return at;
}

/* Make the signer of one direction. */
static void start_signer(ib_bridge_signer_t* signer, const uint8_t secret[IB_BRIDGE_DIGEST_SIZE], uint64_t sender, uint64_t receiver) {
    uint8_t bytes[DIRECTION_LABEL_SIZE + 2 * 8];

    uint8_t* at = put(bytes, DIRECTION_LABEL, DIRECTION_LABEL_SIZE);
    at = put_number(at, sender);
    put_number(at, receiver);

    ib_bridge_hmac(secret, IB_BRIDGE_DIGEST_SIZE, bytes, sizeof(bytes), signer->key);
    signer->count = 0;
}

/* ---- Internal API ---- */

void ib_bridge_proof(const uint8_t* key, size_t key_size, const ib_bridge_side_t* prover, const ib_bridge_side_t* verifier, const char* group, uint8_t proof[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t bytes[LABEL_SIZE + 2 * IB_BRIDGE_WIRE_CHALLENGE_SIZE + 2 * 8 + 1 + IB_NAME_MAX_LENGTH];
    size_t length = strlen(group);

    uint8_t* at = put(bytes, LABEL, LABEL_SIZE);
    at = put(at, verifier->challenge, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    at = put(at, prover->challenge, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    at = put_number(at, prover->id);
    at = put_number(at, verifier->id);
    *at++ = (uint8_t)length;
    at = put(at, group, length);

    ib_bridge_hmac(key, key_size, bytes, (size_t)(at - bytes), proof);
}

void ib_bridge_signers(const uint8_t* key, size_t key_size, const ib_bridge_side_t* ourself, const ib_bridge_side_t* other, const char* group, ib_bridge_signer_t* sent, ib_bridge_signer_t* received) {
    uint8_t bytes[SECRET_LABEL_SIZE + 2 * IB_BRIDGE_WIRE_CHALLENGE_SIZE + 2 * 8 + 1 + IB_NAME_MAX_LENGTH];
    uint8_t secret[IB_BRIDGE_DIGEST_SIZE];
    size_t length = strlen(group);

    /* The same order on the two sides. */
    const ib_bridge_side_t* first = ourself->id < other->id ? ourself : other;
    const ib_bridge_side_t* second = first == ourself ? other : ourself;

    uint8_t* at = put(bytes, SECRET_LABEL, SECRET_LABEL_SIZE);
    at = put(at, first->challenge, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    at = put(at, second->challenge, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    at = put_number(at, first->id);
    at = put_number(at, second->id);
    *at++ = (uint8_t)length;
    at = put(at, group, length);

    ib_bridge_hmac(key, key_size, bytes, (size_t)(at - bytes), secret);
    start_signer(sent, secret, ourself->id, other->id);
    start_signer(received, secret, other->id, ourself->id);
    ib_bridge_wipe(secret, sizeof(secret));
}

void ib_bridge_sign(ib_bridge_signer_t* signer, const void* head, size_t head_size, const void* body, size_t body_size, uint8_t signature[IB_BRIDGE_DIGEST_SIZE]) {
    ib_bridge_hmac_t hmac;
    uint8_t number[8];

    put_number(number, signer->count++);
    ib_bridge_hmac_start(&hmac, signer->key, sizeof(signer->key));
    ib_bridge_hmac_add(&hmac, number, sizeof(number));
    ib_bridge_hmac_add(&hmac, head, head_size);
    ib_bridge_hmac_add(&hmac, body, body_size);
    ib_bridge_hmac_end(&hmac, signature);
}

bool ib_bridge_signature_is_right(ib_bridge_signer_t* signer, const void* bytes, size_t size, const uint8_t signature[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t expected[IB_BRIDGE_DIGEST_SIZE];

    ib_bridge_sign(signer, bytes, size, NULL, 0, expected);
    bool is_right = ib_bridge_digest_is_same(signature, expected);
    ib_bridge_wipe(expected, sizeof(expected)); /* it would be the signature of a message that was forged */
    return is_right;
}
