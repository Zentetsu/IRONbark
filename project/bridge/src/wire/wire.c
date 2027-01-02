/*
 * wire.c — the messages two bridges exchange, as bytes.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3, §4 and §8. The messages are described in wire.h.
 */
#include "wire/wire.h"

#include <string.h>

#include "error/error.h"
#include "topic/topic.h"

static const uint8_t MAGIC[4] = {'I', 'R', 'B', 'K'};
static const uint8_t ANNOUNCEMENT_MAGIC[4] = {'I', 'R', 'B', 'A'};

/** Where the flags of a HELLO are; its challenge follows them. */
#define HELLO_FLAGS_AT (sizeof(MAGIC) + 1 + 8)
/** What a HELLO holds before the name of its group. */
#define HELLO_FIXED_SIZE (HELLO_FLAGS_AT + 1 + IB_BRIDGE_WIRE_CHALLENGE_SIZE)
/** The flags of a HELLO: the bridge has a key. The others are 0. */
#define HELLO_HAS_KEY 1
/** What an announcement holds before the name of its group. */
#define ANNOUNCEMENT_FIXED_SIZE (sizeof(ANNOUNCEMENT_MAGIC) + 1 + 8 + 2)
/** The bytes a name takes. */
#define NAME_MAX_SIZE (1 + IB_NAME_MAX_LENGTH)
/** The content of a PING or of a PONG. */
#define NUMBER_SIZE 8

/* ---- Helpers ---- */

static uint8_t* put_number(uint8_t* at, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; i++) *at++ = (uint8_t)(value >> (8 * i));
    return at;
}

static uint64_t get_number(const uint8_t* at, size_t size) {
    uint64_t value = 0;

    for (size_t i = 0; i < size; i++) value |= (uint64_t)at[i] << (8 * i);
    return value;
}

static uint8_t* put_name(uint8_t* at, const char* name) {
    size_t length = strlen(name);

    *at++ = (uint8_t)length;
    memcpy(at, name, length);
    return at + length;
}

/* Read a name; gives the bytes it takes, 0 when it is not a valid one. */
static size_t get_name(const uint8_t* at, size_t size, char name[IB_NAME_MAX_LENGTH + 1]) {
    if (size < 1 || at[0] > IB_NAME_MAX_LENGTH || size < 1 + (size_t)at[0]) return 0;

    size_t length = at[0];
    memcpy(name, at + 1, length);
    name[length] = '\0';

    /* A zero inside would hide what follows it. */
    return strlen(name) == length && ib_file_name_is_valid(name) ? 1 + length : 0;
}

static ib_err_t decode_hello(const uint8_t* at, size_t size, ib_bridge_message_t* message) {
    if (size < sizeof(MAGIC) + 1 || memcmp(at, MAGIC, sizeof(MAGIC)) != 0) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "not a bridge of IRONBark");

    /* The version before the rest: another version may have another rest. */
    unsigned version = at[sizeof(MAGIC)];
    if (version != IB_BRIDGE_WIRE_VERSION) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "version %u of the protocol, this bridge has version %d", version, IB_BRIDGE_WIRE_VERSION);

    if (size < HELLO_FIXED_SIZE) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a greeting cut short");
    message->id = get_number(at + sizeof(MAGIC) + 1, 8);
    if (message->id == 0) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a greeting without the id of its bridge");

    uint8_t flags = at[HELLO_FLAGS_AT];
    if (flags & ~HELLO_HAS_KEY) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a greeting with unknown flags");
    message->has_key = flags & HELLO_HAS_KEY;
    memcpy(message->challenge, at + HELLO_FLAGS_AT + 1, sizeof(message->challenge));

    size_t name_size = get_name(at + HELLO_FIXED_SIZE, size - HELLO_FIXED_SIZE, message->name);
    if (name_size == 0 || HELLO_FIXED_SIZE + name_size != size) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a greeting with a wrong name of group");

    return IB_OK;
}

/* ---- Internal API ---- */

size_t ib_bridge_wire_hello(uint8_t bytes[IB_BRIDGE_WIRE_HELLO_MAX], uint64_t id, const uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE], const char* group) {
    uint8_t* at = bytes;

    *at++ = IB_BRIDGE_HELLO;
    at = put_number(at, HELLO_FIXED_SIZE + 1 + strlen(group), 4);
    memcpy(at, MAGIC, sizeof(MAGIC));
    at += sizeof(MAGIC);
    *at++ = IB_BRIDGE_WIRE_VERSION;
    at = put_number(at, id, 8);
    *at++ = challenge ? HELLO_HAS_KEY : 0;
    if (challenge)
        memcpy(at, challenge, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    else
        memset(at, 0, IB_BRIDGE_WIRE_CHALLENGE_SIZE);
    at += IB_BRIDGE_WIRE_CHALLENGE_SIZE;
    at = put_name(at, group);

    return (size_t)(at - bytes);
}

size_t ib_bridge_wire_head(uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX], ib_bridge_message_type_t type, const char* name, size_t body_size) {
    size_t name_size = 1 + strlen(name);
    uint8_t* at = bytes;

    if (body_size > IB_BRIDGE_WIRE_MAX_LENGTH - name_size) return 0;

    *at++ = (uint8_t)type;
    at = put_number(at, name_size + body_size, 4);
    at = put_name(at, name);

    return (size_t)(at - bytes);
}

size_t ib_bridge_wire_number(uint8_t bytes[IB_BRIDGE_WIRE_NUMBER_SIZE], ib_bridge_message_type_t type, uint64_t number) {
    uint8_t* at = bytes;

    *at++ = (uint8_t)type;
    at = put_number(at, NUMBER_SIZE, 4);
    at = put_number(at, number, NUMBER_SIZE);

    return (size_t)(at - bytes);
}

size_t ib_bridge_wire_proof(uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE], const uint8_t proof[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t* at = bytes;

    *at++ = IB_BRIDGE_PROOF;
    at = put_number(at, IB_BRIDGE_DIGEST_SIZE, 4);
    memcpy(at, proof, IB_BRIDGE_DIGEST_SIZE);

    return IB_BRIDGE_WIRE_PROOF_SIZE;
}

ib_err_t ib_bridge_wire_measure(const uint8_t* bytes, size_t size, size_t* whole) {
    size_t longest = 0;

    *whole = 0;
    if (size == 0) return IB_OK;

    switch (bytes[0]) {
        case IB_BRIDGE_HELLO:
            longest = HELLO_FIXED_SIZE + NAME_MAX_SIZE;
            break;
        case IB_BRIDGE_WANT:
        case IB_BRIDGE_GONE:
        case IB_BRIDGE_DROP:
            longest = NAME_MAX_SIZE;
            break;
        case IB_BRIDGE_DEFINITION:
        case IB_BRIDGE_VALUES:
            longest = IB_BRIDGE_WIRE_MAX_LENGTH;
            break;
        case IB_BRIDGE_PING:
        case IB_BRIDGE_PONG:
            longest = NUMBER_SIZE;
            break;
        case IB_BRIDGE_PROOF:
            longest = IB_BRIDGE_DIGEST_SIZE;
            break;
        default:
            return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a message of an unknown type (%u)", bytes[0]);
    }

    if (size < IB_BRIDGE_WIRE_HEADER_SIZE) return IB_OK;
    size_t length = (size_t)get_number(bytes + 1, 4);
    if (length > longest) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a message too long (%zu bytes)", length);

    *whole = IB_BRIDGE_WIRE_HEADER_SIZE + length;
    return IB_OK;
}

ib_err_t ib_bridge_wire_decode(const uint8_t* bytes, size_t size, ib_bridge_message_t* message, size_t* used) {
    size_t whole = 0;

    *used = 0;
    ib_err_t err = ib_bridge_wire_measure(bytes, size, &whole);
    if (err != IB_OK || whole == 0 || size < whole) return err;

    size_t length = whole - IB_BRIDGE_WIRE_HEADER_SIZE;
    const uint8_t* content = bytes + IB_BRIDGE_WIRE_HEADER_SIZE;
    memset(message, 0, sizeof(*message));
    message->type = (ib_bridge_message_type_t)bytes[0];

    if (message->type == IB_BRIDGE_HELLO) {
        err = decode_hello(content, length, message);
        if (err != IB_OK) return err;
    } else if (message->type == IB_BRIDGE_PING || message->type == IB_BRIDGE_PONG) {
        if (length != NUMBER_SIZE) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a ping or its answer cut short");
        message->number = get_number(content, NUMBER_SIZE);
    } else if (message->type == IB_BRIDGE_PROOF) {
        if (length != IB_BRIDGE_DIGEST_SIZE) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a proof cut short");
        message->body = content;
        message->body_size = length;
    } else {
        size_t name_size = get_name(content, length, message->name);

        /* The request list and the status are shared memories too, and no topics: a bridge gives them to nobody. */
        if (name_size == 0 || ib_topic_name_is_reserved(message->name)) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a message with a wrong name of topic");

        message->body = content + name_size;
        message->body_size = length - name_size;
        if (message->type != IB_BRIDGE_DEFINITION && message->type != IB_BRIDGE_VALUES && message->body_size != 0)
            return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a message with %zu bytes too many", message->body_size);
    }

    *used = whole;
    return IB_OK;
}

size_t ib_bridge_wire_announcement(uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX], const ib_bridge_announcement_t* announcement) {
    uint8_t* at = bytes;

    memcpy(at, ANNOUNCEMENT_MAGIC, sizeof(ANNOUNCEMENT_MAGIC));
    at += sizeof(ANNOUNCEMENT_MAGIC);
    *at++ = IB_BRIDGE_WIRE_VERSION;
    at = put_number(at, announcement->id, 8);
    at = put_number(at, announcement->port, 2);
    at = put_name(at, announcement->group);

    return (size_t)(at - bytes);
}

bool ib_bridge_wire_decode_announcement(const uint8_t* bytes, size_t size, ib_bridge_announcement_t* announcement) {
    if (size < ANNOUNCEMENT_FIXED_SIZE || memcmp(bytes, ANNOUNCEMENT_MAGIC, sizeof(ANNOUNCEMENT_MAGIC)) != 0) return false;

    const uint8_t* at = bytes + sizeof(ANNOUNCEMENT_MAGIC);
    if (*at++ != IB_BRIDGE_WIRE_VERSION) return false;

    announcement->id = get_number(at, 8);
    announcement->port = (uint16_t)get_number(at + 8, 2);
    if (announcement->id == 0 || announcement->port == 0) return false;

    size_t name_size = get_name(bytes + ANNOUNCEMENT_FIXED_SIZE, size - ANNOUNCEMENT_FIXED_SIZE, announcement->group);
    return name_size != 0 && ANNOUNCEMENT_FIXED_SIZE + name_size == size;
}
