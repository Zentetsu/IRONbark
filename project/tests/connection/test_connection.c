/*
 * test_connection.c — one connection, without the bridge: the messages that are signed, and those that are not.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 and §8.
 * Plan: docs/TEST_PLAN.md §14, CON-01 to CON-06.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The connections are the two ends of a pair of local sockets, or one end and the test. No network and no shared memory.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "connection/connection.h"
#include "ironbark/ironbark.h"
#include "proof/proof.h"
#include "status/status.h"
#include "unity.h"
#include "wire/wire.h"

#define KEY "a key"
#define BODY "values"
/** A VALUES of the topic "cam" with BODY, and its signature. */
#define SMALL_SIZE (IB_BRIDGE_WIRE_HEADER_SIZE + 4 + sizeof(BODY) - 1)
#define SIGNED_SIZE (SMALL_SIZE + IB_BRIDGE_DIGEST_SIZE)

static ib_bridge_connection_t* left = NULL;
static ib_bridge_connection_t* right = NULL;
static int raw = -1; /* the end of the test, when there is no right one */
static ib_bridge_message_t message;

/* ---- Helpers ---- */

/* The two directions: what the left end sends, and what the right one does. */
static void make_signers(ib_bridge_signer_t* of_left, ib_bridge_signer_t* of_right) {
    static const uint8_t challenges[2][IB_BRIDGE_WIRE_CHALLENGE_SIZE] = {{1}, {2}};
    const ib_bridge_side_t a = {.id = 1, .challenge = challenges[0]};
    const ib_bridge_side_t b = {.id = 2, .challenge = challenges[1]};

    ib_bridge_signers((const uint8_t*)KEY, strlen(KEY), &a, &b, "robot", of_left, of_right);
}

static ib_bridge_connection_t* new_connection(int descriptor) {
    TEST_ASSERT_NOT_EQUAL(-1, fcntl(descriptor, F_SETFL, O_NONBLOCK));
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    ib_bridge_connection_t* connection = ib_bridge_connection_new(descriptor, "a test", false, 0);
    TEST_ASSERT_NOT_NULL(connection);
    connection->state = IB_BRIDGE_READY;
    return connection;
}

static void close_all(void) {
    ib_bridge_connection_free(left);
    ib_bridge_connection_free(right);
    left = right = NULL;
    if (raw >= 0) close(raw);
    raw = -1;
}

/* Two ends that are greeted: a connection on the left, and on the right one too or the test itself. */
static void open_pair(bool is_signed, bool is_right_raw) {
    int ends[2];

    close_all();
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, ends));
    left = new_connection(ends[0]);
    left->is_signed = is_signed;
    if (is_signed) make_signers(&left->sent, &left->received);

    if (is_right_raw) {
        raw = ends[1];
        TEST_ASSERT_NOT_EQUAL(-1, fcntl(raw, F_SETFL, O_NONBLOCK));
        return;
    }
    right = new_connection(ends[1]);
    right->is_signed = is_signed;
    if (is_signed) make_signers(&right->received, &right->sent);
}

/* What the right end sends, signed by the test. */
static void make_small(uint8_t bytes[SIGNED_SIZE], ib_bridge_signer_t* signer) {
    size_t size = ib_bridge_wire_head(bytes, IB_BRIDGE_VALUES, "cam", sizeof(BODY) - 1);

    memcpy(bytes + size, BODY, sizeof(BODY) - 1);
    ib_bridge_sign(signer, bytes, SMALL_SIZE, NULL, 0, bytes + SMALL_SIZE);
}

static void put_raw(const void* bytes, size_t size) { TEST_ASSERT_EQUAL((ssize_t)size, write(raw, bytes, size)); }

/* Receive, and take the next message. */
static bool next(ib_bridge_connection_t* connection) {
    ib_bridge_connection_receive(connection);
    return ib_bridge_connection_next(connection, &message);
}

void setUp(void) {}
void tearDown(void) { close_all(); }

/* ---- Tests ---- */

/* CON-01: a signed message, byte by byte: the message as without a key, its length unchanged, then its signature, which
 * counts from 0; each way. The same without a key: no signature, and the counters do not move. */
static void test_bytes(void) {
    ib_bridge_signer_t of_left = {0};
    ib_bridge_signer_t of_right = {0};
    uint8_t expected[SIGNED_SIZE];
    uint8_t bytes[2 * SIGNED_SIZE];

    make_signers(&of_left, &of_right);
    for (int is_signed = 0; is_signed < 2; is_signed++) {
        size_t size = is_signed ? SIGNED_SIZE : SMALL_SIZE;

        open_pair(is_signed, true);
        for (uint64_t i = 0; i < 3; i++) {
            TEST_ASSERT_TRUE(ib_bridge_connection_send(left, IB_BRIDGE_VALUES, "cam", BODY, sizeof(BODY) - 1));
            TEST_ASSERT_EQUAL((ssize_t)size, read(raw, bytes, sizeof(bytes)));
            of_left.count = i;
            make_small(expected, &of_left);
            TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);
            TEST_ASSERT_TRUE(left->sent.count == (is_signed ? i + 1 : 0));

            of_right.count = i;
            make_small(expected, &of_right);
            put_raw(expected, size);
            TEST_ASSERT_TRUE(next(left));
            TEST_ASSERT_EQUAL_STRING("cam", message.name);
            TEST_ASSERT_EQUAL_size_t(sizeof(BODY) - 1, message.body_size);
            TEST_ASSERT_EQUAL_MEMORY(BODY, message.body, message.body_size);
            TEST_ASSERT_TRUE(left->received.count == (is_signed ? i + 1 : 0));
            TEST_ASSERT_FALSE(next(left));
            TEST_ASSERT_FALSE(left->is_broken);
        }
    }
}

/* CON-02: a message with one bit changed, each bit of its type, of its length, of its content and of its signature, is not
 * given, and breaks the connection. A length made larger is waited for, and is refused when the bytes that follow fill it;
 * nothing of it is given before. */
static void test_every_bit(void) {
    static const uint8_t more[8192] = {0};
    ib_bridge_signer_t of_left = {0};
    ib_bridge_signer_t of_right = {0};
    size_t waited = 0;
    size_t by_signature = 0;

    for (size_t bit = 0; bit < 8 * SIGNED_SIZE; bit++) {
        uint8_t bytes[SIGNED_SIZE];

        open_pair(true, true);
        make_signers(&of_left, &of_right);
        make_small(bytes, &of_right);
        bytes[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        put_raw(bytes, sizeof(bytes));

        TEST_ASSERT_FALSE(next(left));
        if (!left->is_broken) {
            /* The bits of the length that are 0 in it, but those above the limit. */
            TEST_ASSERT_TRUE(bit >= 8 && bit < 40);
            waited++;
            if (bit < 8 + 13) {
                put_raw(more, sizeof(more) / 2);
                TEST_ASSERT_FALSE(next(left));
                if (!left->is_broken) put_raw(more, sizeof(more) / 2);
                TEST_ASSERT_FALSE(next(left));
                TEST_ASSERT_TRUE(left->is_broken);
            }
        }
        if (left->is_broken) {
            TEST_ASSERT_TRUE(left->is_refused);
            if (strcmp(left->why, "a message with a wrong signature") == 0) by_signature++;
        }
        TEST_ASSERT_EQUAL_INT64(0, left->heard_at);
        TEST_ASSERT_FALSE(next(left));
    }
    /* The length is 10, 1010 in bits; 28 bits are under the limit: 26 of them make it larger. */
    TEST_ASSERT_EQUAL_size_t(26, waited);
    /* All the bits of the content and of the signature, at least. */
    TEST_ASSERT_TRUE(by_signature >= 8 * (SIGNED_SIZE - IB_BRIDGE_WIRE_HEADER_SIZE));
}

/* CON-03: a message given again, left out, swapped with the next one, sent back to its author, or without a signature
 * breaks the connection; a right one that follows is not looked at. */
static void test_order(void) {
    for (int turn = 0; turn < 5; turn++) {
        ib_bridge_signer_t of_left = {0};
        ib_bridge_signer_t of_right = {0};
        uint8_t bytes[3][SIGNED_SIZE];
        uint8_t back[SIGNED_SIZE];

        open_pair(true, true);
        make_signers(&of_left, &of_right);
        for (int i = 0; i < 3; i++) make_small(bytes[i], &of_right);
        make_small(back, &of_left);

        if (turn == 0) {
            put_raw(bytes[0], SIGNED_SIZE);
            TEST_ASSERT_TRUE(next(left));
            put_raw(bytes[0], SIGNED_SIZE);
            put_raw(bytes[1], SIGNED_SIZE);
        } else if (turn == 1) {
            put_raw(bytes[1], SIGNED_SIZE);
            put_raw(bytes[2], SIGNED_SIZE);
        } else if (turn == 2) {
            put_raw(bytes[1], SIGNED_SIZE);
            put_raw(bytes[0], SIGNED_SIZE);
        } else if (turn == 3) {
            put_raw(back, SIGNED_SIZE);
            put_raw(bytes[0], SIGNED_SIZE);
        } else {
            put_raw(bytes[0], SMALL_SIZE);
            put_raw(bytes[1], SIGNED_SIZE);
        }
        TEST_ASSERT_FALSE(next(left));
        TEST_ASSERT_TRUE(left->is_broken && left->is_refused);
        TEST_ASSERT_EQUAL_STRING("a message with a wrong signature", left->why);
        TEST_ASSERT_FALSE(next(left));
    }
}

/* CON-04: a message of 3 MiB and a small one after it, signed, through sockets that take them in parts: both arrive whole. A
 * message too long is not sent, and is not counted: the next one is right. */
static void test_large(void) {
    const size_t size = 3u * 1024u * 1024u + 7;
    uint8_t* body = malloc(size);
    bool is_there = false;

    TEST_ASSERT_NOT_NULL(body);
    for (size_t i = 0; i < size; i++) body[i] = (uint8_t)(i * 31 + i / 1000);

    open_pair(true, false);
    TEST_ASSERT_TRUE(ib_bridge_connection_send(left, IB_BRIDGE_VALUES, "cam", body, size));
    TEST_ASSERT_FALSE(ib_bridge_connection_send(left, IB_BRIDGE_VALUES, "cam", body, IB_BRIDGE_WIRE_MAX_LENGTH));
    TEST_ASSERT_TRUE(ib_bridge_connection_send(left, IB_BRIDGE_GONE, "cam", NULL, 0));
    TEST_ASSERT_TRUE(left->sent.count == 2);

    for (int i = 0; i < 100000 && !is_there; i++) {
        ib_bridge_connection_flush(left);
        is_there = next(right);
        TEST_ASSERT_FALSE(right->is_broken);
    }
    TEST_ASSERT_TRUE(is_there);
    TEST_ASSERT_EQUAL_size_t(size, message.body_size);
    TEST_ASSERT_EQUAL_MEMORY(body, message.body, size);
    free(body);

    ib_bridge_connection_flush(left);
    TEST_ASSERT_TRUE(next(right));
    TEST_ASSERT_EQUAL_INT(IB_BRIDGE_GONE, message.type);
}

/* CON-05: a signed message that is not whole is not heard of: the time of the peer does not move until its signature is
 * right. Without signatures each byte counts. */
static void test_heard(void) {
    ib_bridge_signer_t of_left = {0};
    ib_bridge_signer_t of_right = {0};
    uint8_t bytes[SIGNED_SIZE];

    make_signers(&of_left, &of_right);
    make_small(bytes, &of_right);

    open_pair(true, true);
    for (size_t i = 0; i < SIGNED_SIZE; i++) {
        TEST_ASSERT_EQUAL_INT64(0, left->heard_at);
        put_raw(bytes + i, 1);
        TEST_ASSERT_EQUAL(i == SIGNED_SIZE - 1, next(left));
    }
    TEST_ASSERT_TRUE(left->heard_at > 0 && left->heard_at <= ib_status_now());

    open_pair(false, true);
    put_raw(bytes, 1);
    TEST_ASSERT_FALSE(next(left));
    TEST_ASSERT_TRUE(left->heard_at > 0);
}

/* CON-06: a connection that is closed holds none of its secrets any more. */
static void test_wiped(void) {
    const ib_bridge_signer_t none = {0};
    const uint8_t zeros[IB_BRIDGE_DIGEST_SIZE] = {0};

    open_pair(true, true);
    memset(left->expected, 0x5a, sizeof(left->expected));
    TEST_ASSERT_TRUE(ib_bridge_connection_send(left, IB_BRIDGE_GONE, "cam", NULL, 0));
    TEST_ASSERT_FALSE(ib_bridge_digest_is_same(zeros, left->sent.key));
    TEST_ASSERT_FALSE(ib_bridge_digest_is_same(zeros, left->received.key));

    ib_bridge_connection_close(left);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(none.key, left->sent.key, sizeof(none.key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(none.key, left->received.key, sizeof(none.key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, left->expected, sizeof(zeros));
    TEST_ASSERT_TRUE(left->sent.count == 0);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_bytes);
    RUN_TEST(test_every_bit);
    RUN_TEST(test_order);
    RUN_TEST(test_large);
    RUN_TEST(test_heard);
    RUN_TEST(test_wiped);
    return UNITY_END();
}
