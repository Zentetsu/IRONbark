/*
 * test_digest.c — SHA-256 and HMAC-SHA-256, and the proof and the signatures made with them.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3.
 * Plan: docs/TEST_PLAN.md §13, DIG-01 to DIG-09.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The expected values are published ones: FIPS 180-4 (the examples of NIST) and RFC 4231. No socket and no shared memory.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "digest/digest.h"
#include "proof/proof.h"
#include "unity.h"

/* ---- Helpers ---- */

/* A digest as the published text. */
static void expect_digest(const char* expected, const uint8_t digest[IB_BRIDGE_DIGEST_SIZE], int line) {
    char text[2 * IB_BRIDGE_DIGEST_SIZE + 1];

    for (size_t i = 0; i < IB_BRIDGE_DIGEST_SIZE; i++) snprintf(text + 2 * i, 3, "%02x", digest[i]);
    UNITY_TEST_ASSERT_EQUAL_STRING(expected, text, line, NULL);
}
#define EXPECT_DIGEST(expected, digest) expect_digest((expected), (digest), __LINE__)

static void sha256(const void* bytes, size_t size, uint8_t result[IB_BRIDGE_DIGEST_SIZE]) {
    ib_bridge_sha256_t digest;

    ib_bridge_sha256_start(&digest);
    ib_bridge_sha256_add(&digest, bytes, size);
    ib_bridge_sha256_end(&digest, result);
}

void setUp(void) {}
void tearDown(void) {}

/* ---- Tests ---- */

/* DIG-01: the examples of FIPS 180-4: "abc", the empty message, the one of 448 bits, a million times 'a'. */
static void test_sha256(void) {
    const char* two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    uint8_t result[IB_BRIDGE_DIGEST_SIZE];
    ib_bridge_sha256_t digest;
    char many[1000];

    sha256("abc", 3, result);
    EXPECT_DIGEST("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", result);
    sha256(NULL, 0, result);
    EXPECT_DIGEST("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", result);
    sha256(two_blocks, 56, result);
    EXPECT_DIGEST("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", result);

    memset(many, 'a', sizeof(many));
    ib_bridge_sha256_start(&digest);
    for (int i = 0; i < 1000; i++) ib_bridge_sha256_add(&digest, many, sizeof(many));
    ib_bridge_sha256_end(&digest, result);
    EXPECT_DIGEST("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", result);
}

/* DIG-02: bytes given in two parts, cut anywhere, give the same as at once, for each size around one and two blocks. */
static void test_cut_anywhere(void) {
    uint8_t whole[IB_BRIDGE_DIGEST_SIZE];
    uint8_t parts[IB_BRIDGE_DIGEST_SIZE];
    ib_bridge_sha256_t digest;

    for (size_t size = 0; size <= 2 * IB_BRIDGE_DIGEST_BLOCK_SIZE + 2; size++) {
        uint8_t* bytes = malloc(size ? size : 1); /* its exact size: AddressSanitizer sees a read past the end */
        TEST_ASSERT_NOT_NULL(bytes);
        for (size_t i = 0; i < size; i++) bytes[i] = (uint8_t)(i * 7 + size);

        sha256(bytes, size, whole);
        for (size_t cut = 0; cut <= size; cut++) {
            ib_bridge_sha256_start(&digest);
            ib_bridge_sha256_add(&digest, bytes, cut);
            ib_bridge_sha256_add(&digest, bytes + cut, size - cut);
            ib_bridge_sha256_end(&digest, parts);
            TEST_ASSERT_EQUAL_UINT8_ARRAY(whole, parts, sizeof(whole));
        }
        free(bytes);
    }
}

/* DIG-03: the test cases of RFC 4231 for HMAC-SHA-256: 1 to 4, and 6 and 7, whose key is longer than a block. */
static void test_hmac(void) {
    uint8_t key[131];
    uint8_t data[50];
    uint8_t result[IB_BRIDGE_DIGEST_SIZE];

    memset(key, 0x0b, 20);
    ib_bridge_hmac(key, 20, "Hi There", 8, result);
    EXPECT_DIGEST("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", result);

    ib_bridge_hmac("Jefe", 4, "what do ya want for nothing?", 28, result);
    EXPECT_DIGEST("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", result);

    memset(key, 0xaa, sizeof(key));
    memset(data, 0xdd, sizeof(data));
    ib_bridge_hmac(key, 20, data, sizeof(data), result);
    EXPECT_DIGEST("773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", result);

    for (uint8_t i = 0; i < 25; i++) key[i] = (uint8_t)(i + 1);
    memset(data, 0xcd, sizeof(data));
    ib_bridge_hmac(key, 25, data, sizeof(data), result);
    EXPECT_DIGEST("82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b", result);

    memset(key, 0xaa, sizeof(key));
    const char* text = "Test Using Larger Than Block-Size Key - Hash Key First";
    ib_bridge_hmac(key, sizeof(key), text, strlen(text), result);
    EXPECT_DIGEST("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", result);

    text = "This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed before being used by the HMAC algorithm.";
    ib_bridge_hmac(key, sizeof(key), text, strlen(text), result);
    EXPECT_DIGEST("9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2", result);
}

/* DIG-07: the test cases 2 and 7 of RFC 4231, given in three parts cut anywhere, and case 3 byte by byte. An HMAC that is
 * ended holds nothing of its key. */
static void test_hmac_in_parts(void) {
    const char* texts[] = {"what do ya want for nothing?",
                           "This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed before being used by the HMAC algorithm."};
    const char* expected[] = {"5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"};
    const ib_bridge_hmac_t empty = {0};
    ib_bridge_hmac_t hmac;
    uint8_t key[131];
    uint8_t result[IB_BRIDGE_DIGEST_SIZE];

    memset(key, 0xaa, sizeof(key));
    for (int i = 0; i < 2; i++) {
        size_t size = strlen(texts[i]);

        for (size_t first = 0; first <= size; first++) {
            for (size_t second = first; second <= size; second++) {
                ib_bridge_hmac_start(&hmac, i == 0 ? (const void*)"Jefe" : key, i == 0 ? 4 : sizeof(key));
                ib_bridge_hmac_add(&hmac, texts[i], first);
                ib_bridge_hmac_add(&hmac, texts[i] + first, second - first);
                ib_bridge_hmac_add(&hmac, texts[i] + second, size - second);
                ib_bridge_hmac_end(&hmac, result);
                EXPECT_DIGEST(expected[i], result);
            }
        }
    }

    const uint8_t byte = 0xdd;
    ib_bridge_hmac_start(&hmac, key, 20);
    for (int i = 0; i < 50; i++) ib_bridge_hmac_add(&hmac, &byte, 1);
    ib_bridge_hmac_add(&hmac, NULL, 0);
    ib_bridge_hmac_end(&hmac, result);
    EXPECT_DIGEST("773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", result);

    TEST_ASSERT_EQUAL_UINT8_ARRAY(empty.pad, hmac.pad, sizeof(hmac.pad));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(empty.digest.block, hmac.digest.block, sizeof(hmac.digest.block));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(empty.digest.state, hmac.digest.state, 8);
}

/* DIG-04: two digests are the same only when no bit differs, wherever it is. */
static void test_is_same(void) {
    uint8_t a[IB_BRIDGE_DIGEST_SIZE];
    uint8_t b[IB_BRIDGE_DIGEST_SIZE];

    memset(a, 0x5a, sizeof(a));
    memcpy(b, a, sizeof(b));
    TEST_ASSERT_TRUE(ib_bridge_digest_is_same(a, b));

    for (size_t bit = 0; bit < 8 * sizeof(b); bit++) {
        b[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        TEST_ASSERT_FALSE(ib_bridge_digest_is_same(a, b));
        b[bit / 8] ^= (uint8_t)(1u << (bit % 8));
    }
}

/* DIG-05: a digest that is ended, and a secret that is wiped, hold zeros only; the byte after a secret is left. */
static void test_wiped(void) {
    const ib_bridge_sha256_t empty = {0};
    ib_bridge_sha256_t digest;
    uint8_t result[IB_BRIDGE_DIGEST_SIZE];
    uint8_t secret[9] = "a secret";
    const uint8_t zeros[8] = {0};

    memset(&digest, 0, sizeof(digest));
    ib_bridge_sha256_start(&digest);
    ib_bridge_sha256_add(&digest, secret, 8);
    ib_bridge_sha256_end(&digest, result);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(empty.block, digest.block, sizeof(digest.block));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(empty.state, digest.state, 8);

    secret[8] = 7;
    ib_bridge_wipe(secret, 8);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, secret, 8);
    TEST_ASSERT_EQUAL_UINT8(7, secret[8]);
}

/* DIG-06: the proof is the HMAC of the bytes of the spec, in this order; it changes with each of its parts, and the proof
 * of one bridge is not the one of the other. */
static void test_proof(void) {
    uint8_t first[IB_BRIDGE_WIRE_CHALLENGE_SIZE];
    uint8_t second[IB_BRIDGE_WIRE_CHALLENGE_SIZE];
    uint8_t bytes[21 + 32 + 32 + 8 + 8 + 1 + 5];
    uint8_t expected[IB_BRIDGE_DIGEST_SIZE];
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];
    const uint8_t key[] = "a key";

    memset(first, 0x11, sizeof(first));
    memset(second, 0x22, sizeof(second));
    const ib_bridge_side_t prover = {.id = 0x8102030405060708u, .challenge = first};
    const ib_bridge_side_t verifier = {.id = 2, .challenge = second};

    memcpy(bytes, "IRONBark bridge proof", 21);
    memset(bytes + 21, 0x22, 32); /* the challenge received */
    memset(bytes + 53, 0x11, 32); /* the challenge sent */
    memcpy(bytes + 85, "\x08\x07\x06\x05\x04\x03\x02\x81", 8);
    memcpy(bytes + 93, "\x02\0\0\0\0\0\0\0", 8);
    memcpy(bytes + 101, "\x05robot", 6);
    ib_bridge_hmac(key, 5, bytes, sizeof(bytes), expected);

    ib_bridge_proof(key, 5, &prover, &verifier, "robot", proof);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, proof, sizeof(proof));

    const ib_bridge_side_t other_id = {.id = 3, .challenge = second};
    const ib_bridge_side_t other_challenge = {.id = 2, .challenge = first};
    const struct {
        size_t key_size;
        const ib_bridge_side_t* prover;
        const ib_bridge_side_t* verifier;
        const char* group;
    } others[] = {{4, &prover, &verifier, "robot"},        {5, &verifier, &prover, "robot"},  {5, &other_id, &verifier, "robot"}, {5, &prover, &other_id, "robot"},
                  {5, &prover, &other_challenge, "robot"}, {5, &prover, &verifier, "robots"}, {5, &prover, &verifier, "robo"}};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        ib_bridge_proof(key, others[i].key_size, others[i].prover, others[i].verifier, others[i].group, proof);
        TEST_ASSERT_FALSE(ib_bridge_digest_is_same(expected, proof));
    }
}

/* DIG-08: what signs each direction is made of the bytes of the spec, in this order; the two bridges make the same, the two
 * directions differ, and both change with the key, each challenge, each id and the group. */
static void test_signers(void) {
    uint8_t small[IB_BRIDGE_WIRE_CHALLENGE_SIZE];
    uint8_t large[IB_BRIDGE_WIRE_CHALLENGE_SIZE];
    uint8_t bytes[22 + 32 + 32 + 8 + 8 + 1 + 5];
    uint8_t direction[25 + 8 + 8];
    uint8_t secret[IB_BRIDGE_DIGEST_SIZE];
    uint8_t expected[2][IB_BRIDGE_DIGEST_SIZE]; /* from the larger id to the smaller one, and back */
    ib_bridge_signer_t sent = {.count = 5};
    ib_bridge_signer_t received = {.count = 5};
    const uint8_t key[] = "a key";

    memset(small, 0x11, sizeof(small));
    memset(large, 0x22, sizeof(large));
    const ib_bridge_side_t a = {.id = 0x8102030405060708u, .challenge = large};
    const ib_bridge_side_t b = {.id = 2, .challenge = small};

    memcpy(bytes, "IRONBark bridge secret", 22);
    memset(bytes + 22, 0x11, 32); /* the challenge of the smaller id */
    memset(bytes + 54, 0x22, 32);
    memcpy(bytes + 86, "\x02\0\0\0\0\0\0\0", 8);
    memcpy(bytes + 94, "\x08\x07\x06\x05\x04\x03\x02\x81", 8);
    memcpy(bytes + 102, "\x05robot", 6);
    ib_bridge_hmac(key, 5, bytes, sizeof(bytes), secret);
    memcpy(direction, "IRONBark bridge direction", 25);
    memcpy(direction + 25, bytes + 94, 8); /* the one that sends */
    memcpy(direction + 33, bytes + 86, 8);
    ib_bridge_hmac(secret, sizeof(secret), direction, sizeof(direction), expected[0]);
    memcpy(direction + 25, bytes + 86, 16);
    ib_bridge_hmac(secret, sizeof(secret), direction, sizeof(direction), expected[1]);
    TEST_ASSERT_FALSE(ib_bridge_digest_is_same(expected[0], expected[1]));

    ib_bridge_signers(key, 5, &a, &b, "robot", &sent, &received);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected[0], sent.key, sizeof(sent.key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected[1], received.key, sizeof(received.key));
    TEST_ASSERT_TRUE(sent.count == 0 && received.count == 0);
    ib_bridge_signers(key, 5, &b, &a, "robot", &sent, &received);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected[1], sent.key, sizeof(sent.key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected[0], received.key, sizeof(received.key));

    const ib_bridge_side_t other_id = {.id = 3, .challenge = small};
    const ib_bridge_side_t other_challenge = {.id = 2, .challenge = large};
    const ib_bridge_side_t a_other_id = {.id = 0x8102030405060709u, .challenge = large};
    const ib_bridge_side_t a_other_challenge = {.id = 0x8102030405060708u, .challenge = small};
    const struct {
        size_t key_size;
        const ib_bridge_side_t* a;
        const ib_bridge_side_t* b;
        const char* group;
    } others[] = {{4, &a, &b, "robot"}, {5, &a, &other_id, "robot"}, {5, &a, &other_challenge, "robot"}, {5, &a_other_id, &b, "robot"}, {5, &a_other_challenge, &b, "robot"}, {5, &a, &b, "robots"}};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        ib_bridge_signers(key, others[i].key_size, others[i].a, others[i].b, others[i].group, &sent, &received);
        TEST_ASSERT_FALSE(ib_bridge_digest_is_same(expected[0], sent.key));
        TEST_ASSERT_FALSE(ib_bridge_digest_is_same(expected[1], received.key));
    }
}

/* DIG-09: a signature is the HMAC of the number of the message, from 0, and of the message, whether it is given in one part
 * or in two; the one that checks counts too, and refuses the same message a second time. */
static void test_signature(void) {
    const uint8_t text[] = "\0\0\0\0\0\0\0\0a message"; /* its number, then it */
    uint8_t bytes[17];
    uint8_t expected[IB_BRIDGE_DIGEST_SIZE];
    uint8_t signature[IB_BRIDGE_DIGEST_SIZE];
    ib_bridge_signer_t sent = {.key = {1, 2, 3}};
    ib_bridge_signer_t received = sent;

    memcpy(bytes, text, sizeof(bytes));
    for (uint8_t i = 0; i < 3; i++) {
        bytes[0] = i;
        ib_bridge_hmac(sent.key, sizeof(sent.key), bytes, sizeof(bytes), expected);
        ib_bridge_sign(&sent, bytes + 8, i, bytes + 8 + i, 9u - i, signature);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, signature, sizeof(signature));
        TEST_ASSERT_TRUE(sent.count == i + 1u);
        TEST_ASSERT_TRUE(ib_bridge_signature_is_right(&received, bytes + 8, 9, signature));
    }
    TEST_ASSERT_FALSE(ib_bridge_signature_is_right(&received, bytes + 8, 9, signature));

    /* A number of more than 32 bits. */
    sent.count = 0x0102030405060708u;
    memcpy(bytes, "\x08\x07\x06\x05\x04\x03\x02\x01", 8);
    ib_bridge_hmac(sent.key, sizeof(sent.key), bytes, sizeof(bytes), expected);
    ib_bridge_sign(&sent, bytes + 8, 9, NULL, 0, signature);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, signature, sizeof(signature));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_sha256);
    RUN_TEST(test_cut_anywhere);
    RUN_TEST(test_hmac);
    RUN_TEST(test_hmac_in_parts);
    RUN_TEST(test_is_same);
    RUN_TEST(test_wiped);
    RUN_TEST(test_proof);
    RUN_TEST(test_signers);
    RUN_TEST(test_signature);
    return UNITY_END();
}
