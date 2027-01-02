/*
 * test_wire.c — the messages between two bridges, as bytes.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3, §4 and §8.
 * Plan: docs/TEST_PLAN.md §10, WIR-01 to WIR-14.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * No socket and no shared memory. Bytes to decode are put in a block of their exact size, so that AddressSanitizer sees
 * a read past their end.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ironbark/ironbark.h"
#include "unity.h"
#include "wire/wire.h"

#define LONGEST_NAME "abcdefghijklmnopqrstuvwxy" /* 25 characters */

static const ib_bridge_message_type_t WITHOUT_BODY[] = {IB_BRIDGE_WANT, IB_BRIDGE_GONE, IB_BRIDGE_DROP};
static const ib_bridge_message_type_t WITH_BODY[] = {IB_BRIDGE_DEFINITION, IB_BRIDGE_VALUES};

static const uint8_t CHALLENGE[IB_BRIDGE_WIRE_CHALLENGE_SIZE] = {0xf0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 0xff};

static ib_bridge_message_t message;
static size_t used;

/* ---- Helpers ---- */

/* Decode bytes from a block of their exact size; the body of the message is not to be read after. */
static ib_err_t decode(const uint8_t* bytes, size_t size) {
    uint8_t* exact = malloc(size ? size : 1);
    TEST_ASSERT_NOT_NULL(exact);
    if (size) memcpy(exact, bytes, size);

    used = 999;
    ib_err_t err = ib_bridge_wire_decode(exact, size, &message, &used);
    free(exact);
    return err;
}

/* A message whose content is a name given as it is, right or wrong. */
static size_t with_name(uint8_t* bytes, uint8_t type, uint8_t length, const char* characters, size_t count) {
    bytes[0] = type;
    bytes[1] = (uint8_t)(1 + count);
    bytes[2] = bytes[3] = bytes[4] = 0;
    bytes[5] = length;
    memcpy(bytes + 6, characters, count);
    return 6 + count;
}

/* The same for an announcement. */
static bool hear(const uint8_t* bytes, size_t size, ib_bridge_announcement_t* announcement) {
    uint8_t* exact = malloc(size ? size : 1);
    TEST_ASSERT_NOT_NULL(exact);
    if (size) memcpy(exact, bytes, size);

    bool is_good = ib_bridge_wire_decode_announcement(exact, size, announcement);
    free(exact);
    return is_good;
}

void setUp(void) {}
void tearDown(void) {}

/* ---- Tests ---- */

/* WIR-01: a HELLO, byte by byte, and decoded: with a key, its flag and its challenge; without, zeros. */
static void test_hello(void) {
    uint8_t expected[57] = {1, 52, 0, 0, 0, 'I', 'R', 'B', 'K', 4, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x81, 0};
    const uint8_t zeros[IB_BRIDGE_WIRE_CHALLENGE_SIZE] = {0};
    uint8_t bytes[IB_BRIDGE_WIRE_HELLO_MAX];

    memcpy(expected + 51, "\5robot", 6);
    size_t size = ib_bridge_wire_hello(bytes, 0x8102030405060708u, NULL, "robot");
    TEST_ASSERT_EQUAL_size_t(sizeof(expected), size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);

    TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
    TEST_ASSERT_EQUAL_size_t(size, used);
    TEST_ASSERT_EQUAL(IB_BRIDGE_HELLO, message.type);
    TEST_ASSERT_TRUE(message.id == 0x8102030405060708u);
    TEST_ASSERT_FALSE(message.has_key);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, message.challenge, sizeof(zeros));
    TEST_ASSERT_EQUAL_STRING("robot", message.name);

    expected[18] = 1;
    memcpy(expected + 19, CHALLENGE, sizeof(CHALLENGE));
    size = ib_bridge_wire_hello(bytes, 0x8102030405060708u, CHALLENGE, "robot");
    TEST_ASSERT_EQUAL_size_t(sizeof(expected), size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);
    TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
    TEST_ASSERT_TRUE(message.has_key);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(CHALLENGE, message.challenge, sizeof(CHALLENGE));
    TEST_ASSERT_EQUAL_STRING("robot", message.name);

    size = ib_bridge_wire_hello(bytes, 1, CHALLENGE, LONGEST_NAME);
    TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_WIRE_HELLO_MAX, size);
    TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
    TEST_ASSERT_EQUAL_STRING(LONGEST_NAME, message.name);
}

/* WIR-02: the five messages about a topic, byte by byte, and decoded; the longest name; an empty body. */
static void test_the_other_messages(void) {
    uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX + 3];

    for (size_t i = 0; i < 3; i++) {
        const uint8_t expected[] = {(uint8_t)WITHOUT_BODY[i], 4, 0, 0, 0, 3, 'c', 'a', 'm'};

        size_t size = ib_bridge_wire_head(bytes, WITHOUT_BODY[i], "cam", 0);
        TEST_ASSERT_EQUAL_size_t(sizeof(expected), size);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
        TEST_ASSERT_EQUAL_size_t(size, used);
        TEST_ASSERT_EQUAL(WITHOUT_BODY[i], message.type);
        TEST_ASSERT_EQUAL_STRING("cam", message.name);
        TEST_ASSERT_EQUAL_size_t(0, message.body_size);
    }

    for (size_t i = 0; i < 2; i++) {
        size_t size = ib_bridge_wire_head(bytes, WITH_BODY[i], LONGEST_NAME, 3);
        TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_WIRE_HEAD_MAX, size);
        TEST_ASSERT_EQUAL_UINT8(1 + 25 + 3, bytes[1]);
        memcpy(bytes + size, "xyz", 3);

        /* Decoded in place: the body points into the bytes. */
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size + 3, &message, &used));
        TEST_ASSERT_EQUAL_size_t(size + 3, used);
        TEST_ASSERT_EQUAL(WITH_BODY[i], message.type);
        TEST_ASSERT_EQUAL_STRING(LONGEST_NAME, message.name);
        TEST_ASSERT_EQUAL_PTR(bytes + size, message.body);
        TEST_ASSERT_EQUAL_size_t(3, message.body_size);

        size = ib_bridge_wire_head(bytes, WITH_BODY[i], "a", 0);
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
        TEST_ASSERT_EQUAL_size_t(0, message.body_size);
    }
}

/* WIR-03: a message cut at any byte is one that is not whole yet, never an error and never a message; two that follow
 * each other are taken one at a time. */
static void test_cut_messages(void) {
    uint8_t bytes[128];
    size_t sizes[3];

    sizes[0] = ib_bridge_wire_hello(bytes, 77, CHALLENGE, "robot");
    for (size_t cut = 0; cut < sizes[0]; cut++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, cut));
        TEST_ASSERT_EQUAL_size_t(0, used);
    }

    sizes[1] = ib_bridge_wire_head(bytes, IB_BRIDGE_WANT, "camera", 0);
    for (size_t cut = 0; cut < sizes[1]; cut++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, cut));
        TEST_ASSERT_EQUAL_size_t(0, used);
    }

    sizes[2] = ib_bridge_wire_head(bytes + sizes[1], IB_BRIDGE_VALUES, "lidar", 4) + 4;
    memset(bytes + sizes[1] + sizes[2] - 4, 7, 4);
    for (size_t cut = 0; cut < sizes[2]; cut++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes + sizes[1], cut));
        TEST_ASSERT_EQUAL_size_t(0, used);
    }

    TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, sizes[1] + sizes[2]));
    TEST_ASSERT_EQUAL_size_t(sizes[1], used);
    TEST_ASSERT_EQUAL_STRING("camera", message.name);
}

/* WIR-04: an unknown type is refused at its first byte. */
static void test_unknown_types(void) {
    uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX];

    size_t size = ib_bridge_wire_head(bytes, IB_BRIDGE_WANT, "cam", 0);
    for (int type = 0; type < 256; type++) {
        bytes[0] = (uint8_t)type;
        bool is_known = type >= 1 && type <= 9;

        TEST_ASSERT_EQUAL_HEX(is_known ? IB_OK : IB_ERR_INVALID_ARGUMENT, decode(bytes, 1));
        TEST_ASSERT_EQUAL_size_t(0, used);
        if (!is_known) TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, size));
    }
}

/* WIR-05: a length above the limit of its type is refused from the header alone; the limit itself is not. A message too
 * long is not encoded. */
static void test_too_long(void) {
    uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX] = {0};
    const struct {
        uint8_t type;
        uint32_t longest;
    } limits[] = {
        {IB_BRIDGE_HELLO, 72}, {IB_BRIDGE_WANT, 26}, {IB_BRIDGE_GONE, 26}, {IB_BRIDGE_DROP, 26}, {IB_BRIDGE_DEFINITION, IB_BRIDGE_WIRE_MAX_LENGTH}, {IB_BRIDGE_VALUES, IB_BRIDGE_WIRE_MAX_LENGTH},
        {IB_BRIDGE_PING, 8},   {IB_BRIDGE_PONG, 8},  {IB_BRIDGE_PROOF, 32}};

    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        const uint32_t lengths[] = {limits[i].longest, limits[i].longest + 1, UINT32_MAX};

        for (size_t j = 0; j < 3; j++) {
            bytes[0] = limits[i].type;
            for (int k = 0; k < 4; k++) bytes[1 + k] = (uint8_t)(lengths[j] >> (8 * k));
            TEST_ASSERT_EQUAL_HEX(j == 0 ? IB_OK : IB_ERR_INVALID_ARGUMENT, decode(bytes, 5));
            TEST_ASSERT_EQUAL_size_t(0, used);
        }
    }

    TEST_ASSERT_NOT_EQUAL(0, ib_bridge_wire_head(bytes, IB_BRIDGE_VALUES, "cam", IB_BRIDGE_WIRE_MAX_LENGTH - 4));
    TEST_ASSERT_EQUAL_size_t(0, ib_bridge_wire_head(bytes, IB_BRIDGE_VALUES, "cam", IB_BRIDGE_WIRE_MAX_LENGTH - 3));
    TEST_ASSERT_EQUAL_size_t(0, ib_bridge_wire_head(bytes, IB_BRIDGE_VALUES, "cam", SIZE_MAX));
}

/* WIR-06: wrong names: empty, longer than the message, with a wrong character, with a zero inside, too long, the names
 * of the request list and of the status; a message without a name, and one with bytes after it. */
static void test_wrong_names(void) {
    uint8_t bytes[64];
    const uint8_t types[] = {IB_BRIDGE_WANT, IB_BRIDGE_DEFINITION, IB_BRIDGE_VALUES, IB_BRIDGE_GONE, IB_BRIDGE_DROP};

    for (size_t i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, with_name(bytes, types[i], 3, "cam", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 0, "", 0)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 4, "cam", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 3, "c/m", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 3, "9am", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 3, "ca\0", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 26, LONGEST_NAME "z", 26)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 255, "cam", 3)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 17, "ironbark_requests", 17)));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, types[i], 15, "ironbark_status", 15)));

        const uint8_t nothing[] = {types[i], 0, 0, 0, 0};
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(nothing, 5));
    }

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, with_name(bytes, IB_BRIDGE_WANT, 3, "camx", 4)));
}

/* WIR-07: wrong greetings: another magic, another version (whatever follows it), no id, unknown flags, a wrong group, cut
 * or too long inside its length. */
static void test_wrong_hellos(void) {
    uint8_t good[IB_BRIDGE_WIRE_HELLO_MAX + 1] = {0};
    uint8_t bytes[sizeof(good)];
    size_t size = ib_bridge_wire_hello(good, 5, CHALLENGE, "robot");

    memcpy(bytes, good, sizeof(good));
    bytes[5] = 'X';
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, size));

    memcpy(bytes, good, sizeof(good));
    bytes[9] = 2;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, size));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ib_last_error_message(), "version 2"), ib_last_error_message());
    bytes[1] = 5; /* nothing after the version */
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, 10));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ib_last_error_message(), "version 2"), ib_last_error_message());

    memcpy(bytes, good, sizeof(good));
    bytes[10] = 0; /* the id, 5 */
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, size));

    for (int flags = 0; flags < 256; flags++) {
        memcpy(bytes, good, sizeof(good));
        bytes[18] = (uint8_t)flags;
        TEST_ASSERT_EQUAL_HEX(flags <= 1 ? IB_OK : IB_ERR_INVALID_ARGUMENT, decode(bytes, size));
    }

    memcpy(bytes, good, sizeof(good));
    bytes[52] = '-';
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, size));

    for (uint8_t length = 0; length <= 53; length++) {
        memcpy(bytes, good, sizeof(good));
        bytes[1] = length;
        TEST_ASSERT_EQUAL_HEX(length == 52 ? IB_OK : IB_ERR_INVALID_ARGUMENT, decode(bytes, 5u + length));
    }
}

/* WIR-08: random bytes, and good messages with random bytes changed: no crash, no read past the end, and a message that
 * is accepted fits its bytes. */
static void test_random_bytes(void) {
    uint8_t bytes[96];
    uint32_t random = 20270101; /* the same bytes at each run */

    for (int round = 0; round < 200000; round++) {
        size_t size = 0;

        if (round % 2) {
            size = round % 4 == 1 ? ib_bridge_wire_hello(bytes, 99, CHALLENGE, "robot") : ib_bridge_wire_head(bytes, WITH_BODY[round % 8 == 3], "camera", 9) + 9;
        } else {
            size = (size_t)(random % sizeof(bytes));
        }
        for (size_t i = 0; i < size; i++) {
            random = random * 1664525u + 1013904223u;
            if (round % 2 == 0 || (random >> 16) % 16 == 0) bytes[i] = (uint8_t)(random >> 24);
        }
        if (round % 2 == 0 && size > 5) { /* otherwise nearly every length is too long */
            bytes[0] = (uint8_t)(1 + bytes[0] % 9);
            bytes[1] %= 96;
            bytes[2] = bytes[3] = bytes[4] = 0;
        }

        uint8_t* exact = malloc(size ? size : 1);
        TEST_ASSERT_NOT_NULL(exact);
        memcpy(exact, bytes, size);
        ib_err_t err = ib_bridge_wire_decode(exact, size, &message, &used);

        TEST_ASSERT_TRUE(err == IB_OK || err == IB_ERR_INVALID_ARGUMENT);
        TEST_ASSERT_TRUE(used <= size);
        if (err == IB_OK && used > 0 && message.body_size > 0) {
            TEST_ASSERT_TRUE(message.body > exact && message.body + message.body_size == exact + used);
        }
        free(exact);
    }
}

/* WIR-09: a PING and a PONG, byte by byte, and decoded; cut at any byte, not whole yet; with a length that is not 8,
 * refused. */
static void test_ping_and_pong(void) {
    const ib_bridge_message_type_t types[] = {IB_BRIDGE_PING, IB_BRIDGE_PONG};
    uint8_t bytes[IB_BRIDGE_WIRE_NUMBER_SIZE];

    for (size_t i = 0; i < 2; i++) {
        const uint8_t expected[] = {(uint8_t)(7 + i), 8, 0, 0, 0, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x81};

        size_t size = ib_bridge_wire_number(bytes, types[i], 0x8102030405060708u);
        TEST_ASSERT_EQUAL_size_t(sizeof(expected), size);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);

        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, size));
        TEST_ASSERT_EQUAL_size_t(size, used);
        TEST_ASSERT_EQUAL(types[i], message.type);
        TEST_ASSERT_TRUE(message.number == 0x8102030405060708u);
        TEST_ASSERT_EQUAL_STRING("", message.name);
        TEST_ASSERT_EQUAL_size_t(0, message.body_size);

        for (size_t cut = 0; cut < size; cut++) {
            TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, cut));
            TEST_ASSERT_EQUAL_size_t(0, used);
        }
        for (uint8_t length = 0; length < 8; length++) {
            bytes[1] = length;
            TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, 5u + length));
        }
    }
}

/* WIR-10: an announcement, byte by byte, and decoded; the longest name of a group. */
static void test_announcement(void) {
    const uint8_t expected[] = {'I', 'R', 'B', 'A', 4, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x81, 0xb8, 0xba, 5, 'r', 'o', 'b', 'o', 't'};
    ib_bridge_announcement_t given = {.id = 0x8102030405060708u, .port = 47800, .group = "robot"};
    ib_bridge_announcement_t heard;
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX];

    size_t size = ib_bridge_wire_announcement(bytes, &given);
    TEST_ASSERT_EQUAL_size_t(sizeof(expected), size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);

    TEST_ASSERT_TRUE(hear(bytes, size, &heard));
    TEST_ASSERT_TRUE(heard.id == given.id);
    TEST_ASSERT_EQUAL_UINT16(47800, heard.port);
    TEST_ASSERT_EQUAL_STRING("robot", heard.group);

    given = (ib_bridge_announcement_t){.id = 1, .port = 65535, .group = LONGEST_NAME};
    size = ib_bridge_wire_announcement(bytes, &given);
    TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX, size);
    TEST_ASSERT_TRUE(hear(bytes, size, &heard));
    TEST_ASSERT_EQUAL_UINT16(65535, heard.port);
    TEST_ASSERT_EQUAL_STRING(LONGEST_NAME, heard.group);
}

/* WIR-11: what is no announcement is refused, without a message: cut at any byte, a byte too many, another magic (the
 * one of a HELLO too), another version, no id, no port, wrong names of group. */
static void test_wrong_announcements(void) {
    const ib_bridge_announcement_t given = {.id = 5, .port = 300, .group = "robot"};
    ib_bridge_announcement_t heard;
    uint8_t good[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX + 1] = {0};
    uint8_t bytes[sizeof(good)];
    size_t size = ib_bridge_wire_announcement(good, &given);

    ib_bridge_wire_decode((const uint8_t[]){0}, 1, &message, &used);
    const char* before = ib_last_error_message();
    char kept[256];
    snprintf(kept, sizeof(kept), "%s", before);

    TEST_ASSERT_TRUE(hear(good, size, &heard));
    for (size_t cut = 0; cut < size; cut++) TEST_ASSERT_FALSE(hear(good, cut, &heard));
    TEST_ASSERT_FALSE(hear(good, size + 1, &heard));

    const struct {
        size_t at; /* the byte changed */
        uint8_t value;
    } wrong[] = {{0, 'X'},  {3, 'K'},  {4, IB_BRIDGE_WIRE_VERSION - 1}, {4, IB_BRIDGE_WIRE_VERSION + 1}, {5, 0} /* the id */, {15, 0}, {15, 4}, {15, 6}, {15, 26}, {15, 255}, {16, '9'},
                 {17, '/'}, {20, '\0'}};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        memcpy(bytes, good, sizeof(good));
        bytes[wrong[i].at] = wrong[i].value;
        TEST_ASSERT_FALSE_MESSAGE(hear(bytes, size, &heard), "a wrong byte was accepted");
    }

    memcpy(bytes, good, sizeof(good));
    bytes[13] = bytes[14] = 0; /* the port */
    TEST_ASSERT_FALSE(hear(bytes, size, &heard));
    bytes[14] = 1;
    TEST_ASSERT_TRUE(hear(bytes, size, &heard));

    TEST_ASSERT_EQUAL_STRING(kept, ib_last_error_message());
}

/* WIR-12: random bytes, and good announcements with random bytes changed: no crash, no read past the end, and what is
 * accepted is exactly what its bytes say. */
static void test_random_announcements(void) {
    const ib_bridge_announcement_t given = {.id = 99, .port = 47800, .group = "robot"};
    ib_bridge_announcement_t heard;
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX + 8];
    uint8_t again[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX];
    uint32_t random = 20270101; /* the same bytes at each run */
    int accepted = 0;

    for (int round = 0; round < 100000; round++) {
        size_t size = round % 2 ? ib_bridge_wire_announcement(bytes, &given) : (random >> 8) % sizeof(bytes);

        for (size_t i = 0; i < size; i++) {
            random = random * 1664525u + 1013904223u;
            if (round % 2 == 0 || (random >> 16) % 16 == 0) bytes[i] = (uint8_t)(random >> 24);
        }
        if (round % 4 == 0 && size >= 5) memcpy(bytes, "IRBA\3", 5); /* otherwise nothing after the magic is looked at */

        if (!hear(bytes, size, &heard)) continue;
        accepted++;
        TEST_ASSERT_EQUAL_size_t(size, ib_bridge_wire_announcement(again, &heard));
        TEST_ASSERT_EQUAL_UINT8_ARRAY(bytes, again, size);
    }
    TEST_ASSERT_TRUE(accepted > 1000);
}

/* WIR-13: a PROOF, byte by byte, and decoded; cut at any byte, not whole yet; with a length that is not 32, refused. */
static void test_proof(void) {
    uint8_t expected[IB_BRIDGE_WIRE_PROOF_SIZE] = {9, 32, 0, 0, 0};
    uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE];

    memcpy(expected + 5, CHALLENGE, sizeof(CHALLENGE)); /* any 32 bytes */
    size_t size = ib_bridge_wire_proof(bytes, CHALLENGE);
    TEST_ASSERT_EQUAL_size_t(37, size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, size);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size, &message, &used)); /* in place: its body points there */
    TEST_ASSERT_EQUAL_size_t(size, used);
    TEST_ASSERT_EQUAL(IB_BRIDGE_PROOF, message.type);
    TEST_ASSERT_EQUAL_STRING("", message.name);
    TEST_ASSERT_EQUAL_PTR(bytes + 5, message.body);
    TEST_ASSERT_EQUAL_size_t(32, message.body_size);

    for (size_t cut = 0; cut < size; cut++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, decode(bytes, cut));
        TEST_ASSERT_EQUAL_size_t(0, used);
    }
    for (uint8_t length = 0; length < 32; length++) {
        bytes[1] = length;
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, decode(bytes, 5u + length));
    }
}

/* WIR-14: the size of a message is known from its type and its length, before the rest is there and whatever the rest is;
 * it is 0 until the length is there, and a wrong type or a length too large is refused. */
static void test_measure(void) {
    uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX] = {IB_BRIDGE_VALUES, 0, 0, 0, 0x10};
    size_t whole = 999;

    for (size_t size = 0; size < IB_BRIDGE_WIRE_HEADER_SIZE; size++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_measure(bytes, size, &whole));
        TEST_ASSERT_EQUAL_size_t(0, whole);
    }
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_measure(bytes, IB_BRIDGE_WIRE_HEADER_SIZE, &whole));
    TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_WIRE_HEADER_SIZE + (size_t)IB_BRIDGE_WIRE_MAX_LENGTH, whole);

    bytes[1] = 1;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_wire_measure(bytes, IB_BRIDGE_WIRE_HEADER_SIZE, &whole));
    TEST_ASSERT_EQUAL_size_t(0, whole);
    bytes[0] = 10;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_wire_measure(bytes, 1, &whole));

    const uint8_t want[] = {IB_BRIDGE_WANT, 2, 0, 0, 0, 0xff, 0xff, 0xff}; /* no name there: not looked at */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_measure(want, sizeof(want), &whole));
    TEST_ASSERT_EQUAL_size_t(7, whole);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_hello);
    RUN_TEST(test_the_other_messages);
    RUN_TEST(test_cut_messages);
    RUN_TEST(test_unknown_types);
    RUN_TEST(test_too_long);
    RUN_TEST(test_wrong_names);
    RUN_TEST(test_wrong_hellos);
    RUN_TEST(test_random_bytes);
    RUN_TEST(test_ping_and_pong);
    RUN_TEST(test_announcement);
    RUN_TEST(test_wrong_announcements);
    RUN_TEST(test_random_announcements);
    RUN_TEST(test_proof);
    RUN_TEST(test_measure);
    return UNITY_END();
}
