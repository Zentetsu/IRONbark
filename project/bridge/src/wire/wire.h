/*
 * wire.h — the messages two bridges exchange, as bytes. No socket: these functions work on buffers only.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3, §4 and §8.
 * Internal: not installed.
 *
 * Every message (numbers little-endian):
 *
 *     uint8   its type
 *     uint32  the length of what follows
 *     bytes   the content
 *
 * When the two bridges have a key, each message after the PROOF is followed by its signature, 32 bytes (proof.h). It is not
 * in the length, and these functions do not see it: the module connection adds it and takes it off.
 *
 * A name is 1 byte for its length, then its characters. The contents:
 *
 *     HELLO       "IRBK", uint8 the version of the protocol, uint64 the id of the bridge (not 0), uint8 its flags, 32 bytes
 *                 its challenge (zeros without a key), the name of its group
 *     WANT        the name of a topic
 *     DEFINITION  the name of a topic, then its definition (source.h) to the end
 *     VALUES      the name of a topic, then a block (values.h) to the end
 *     GONE        the name of a topic
 *     DROP        the name of a topic
 *     PING        uint64 a number of the sender
 *     PONG        uint64 the number of the PING it answers
 *     PROOF       32 bytes, the proof that the bridge has the key (proof.h)
 *
 * The announcement of a bridge is no message of a connection: it is one datagram, with no type and no length.
 *
 *     "IRBA", uint8 the version of the protocol, uint64 the id of the bridge (not 0), uint16 its TCP port (not 0), the
 *     name of its group
 */
#ifndef IB_BRIDGE_WIRE_H
#define IB_BRIDGE_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "digest/digest.h"
#include "file/file.h"
#include "ironbark/ironbark.h"

/* ---- Defines ---- */

/** The version of the protocol: two bridges talk only when they have the same. */
#define IB_BRIDGE_WIRE_VERSION 4
/** The type and the length of a message. */
#define IB_BRIDGE_WIRE_HEADER_SIZE 5
/** The longest content of a message, 256 MiB: a longer one is refused before anything of it is kept. */
#define IB_BRIDGE_WIRE_MAX_LENGTH (256u * 1024u * 1024u)
/** The most bytes of a message before its body: its header and the name of its topic. */
#define IB_BRIDGE_WIRE_HEAD_MAX (IB_BRIDGE_WIRE_HEADER_SIZE + 1 + IB_NAME_MAX_LENGTH)
/** The random bytes of a HELLO, for the proof of the key. */
#define IB_BRIDGE_WIRE_CHALLENGE_SIZE 32
/** The most bytes of a HELLO. */
#define IB_BRIDGE_WIRE_HELLO_MAX (IB_BRIDGE_WIRE_HEAD_MAX + 4 + 1 + 8 + 1 + IB_BRIDGE_WIRE_CHALLENGE_SIZE)
/** The bytes of a PROOF. */
#define IB_BRIDGE_WIRE_PROOF_SIZE (IB_BRIDGE_WIRE_HEADER_SIZE + IB_BRIDGE_DIGEST_SIZE)
/** The bytes of a PING or of a PONG. */
#define IB_BRIDGE_WIRE_NUMBER_SIZE (IB_BRIDGE_WIRE_HEADER_SIZE + 8)
/** The most bytes of an announcement. */
#define IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX (4 + 1 + 8 + 2 + 1 + IB_NAME_MAX_LENGTH)

/* ---- Types ---- */

typedef enum {
    IB_BRIDGE_HELLO = 1,      /* the first message of each side */
    IB_BRIDGE_WANT = 2,       /* from the bridge of a guest: do you host this topic? */
    IB_BRIDGE_DEFINITION = 3, /* from the bridge of the host: make the copy from this */
    IB_BRIDGE_VALUES = 4,     /* from either one: the fields that changed */
    IB_BRIDGE_GONE = 5,       /* from the bridge of the host: the host stopped */
    IB_BRIDGE_DROP = 6,       /* from the bridge of a guest: stop sending */
    IB_BRIDGE_PING = 7,       /* from either one: answer at once */
    IB_BRIDGE_PONG = 8,       /* the answer */
    IB_BRIDGE_PROOF = 9       /* after the HELLO, from each side when both have a key: I have the same one */
} ib_bridge_message_type_t;

/** A message that was decoded. */
typedef struct {
    ib_bridge_message_type_t type;
    char name[IB_NAME_MAX_LENGTH + 1];                /* of the topic; of the group for a HELLO; "" for a PING, a PONG or a PROOF */
    uint64_t id;                                      /* of the bridge, for a HELLO */
    bool has_key;                                     /* of a HELLO: the bridge has a key */
    uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE]; /* of a HELLO */
    uint64_t number;                                  /* of a PING or a PONG */
    const uint8_t* body;                              /* of a DEFINITION or a VALUES, and the proof of a PROOF: inside the bytes that were decoded */
    size_t body_size;
} ib_bridge_message_t;

/** What a bridge says of itself to those that do not know it yet. */
typedef struct {
    uint64_t id;
    uint16_t port; /* the TCP port it listens on */
    char group[IB_NAME_MAX_LENGTH + 1];
} ib_bridge_announcement_t;

/* ---- Functions ---- */

/**
 * Encode a HELLO.
 * @param bytes Where it goes.
 * @param id The id of this bridge; not 0.
 * @param challenge The random bytes that the peer must answer; NULL when this bridge has no key.
 * @param group The name of its group; valid.
 * @return Its size.
 */
size_t ib_bridge_wire_hello(uint8_t bytes[IB_BRIDGE_WIRE_HELLO_MAX], uint64_t id, const uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE], const char* group);

/**
 * Encode what comes before the body of a message about a topic: the whole message when it has no body. The body is sent after
 * it as it is, so that a large one is not copied here.
 * @param bytes Where it goes.
 * @param type The type; one that is about a topic.
 * @param name The name of the topic; valid.
 * @param body_size The size of the body; 0 for none.
 * @return Its size; 0 when the message would be longer than IB_BRIDGE_WIRE_MAX_LENGTH.
 */
size_t ib_bridge_wire_head(uint8_t bytes[IB_BRIDGE_WIRE_HEAD_MAX], ib_bridge_message_type_t type, const char* name, size_t body_size);

/**
 * Encode a PING or a PONG.
 * @param bytes Where it goes.
 * @param type Which of the two.
 * @param number The number.
 * @return Its size: IB_BRIDGE_WIRE_NUMBER_SIZE.
 */
size_t ib_bridge_wire_number(uint8_t bytes[IB_BRIDGE_WIRE_NUMBER_SIZE], ib_bridge_message_type_t type, uint64_t number);

/**
 * Encode a PROOF.
 * @param bytes Where it goes.
 * @param proof The proof.
 * @return Its size: IB_BRIDGE_WIRE_PROOF_SIZE.
 */
size_t ib_bridge_wire_proof(uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE], const uint8_t proof[IB_BRIDGE_DIGEST_SIZE]);

/**
 * Give the size of the message that some bytes start with, from its type and its length: nothing else of it is looked at.
 * Safe on any bytes. A wrong type or a length above the limit of its type is refused as soon as it is there.
 * @param bytes The bytes received.
 * @param size How many.
 * @param whole The size of the whole message, which may be more than size; 0 when its length is not there yet.
 * @return As ib_bridge_wire_decode.
 */
ib_err_t ib_bridge_wire_measure(const uint8_t* bytes, size_t size, size_t* whole);

/**
 * Decode the message that some bytes start with. Safe on any bytes. A wrong message is refused as soon as the bytes
 * received show it: not after the whole of its announced length.
 * @param bytes The bytes received.
 * @param size How many.
 * @param message The message; its body points into bytes.
 * @param used The size of the message; 0 when it is not whole yet.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT for what is no message of this protocol: the connection is to close.
 *         ib_last_error_message says why.
 */
ib_err_t ib_bridge_wire_decode(const uint8_t* bytes, size_t size, ib_bridge_message_t* message, size_t* used);

/**
 * Encode an announcement.
 * @param bytes Where it goes.
 * @param announcement What to announce; valid.
 * @return Its size.
 */
size_t ib_bridge_wire_announcement(uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX], const ib_bridge_announcement_t* announcement);

/**
 * Decode an announcement. Safe on any bytes. Anyone may send anything to the port: what is wrong is no error, and sets no
 * message.
 * @param bytes The whole datagram.
 * @param size How many bytes it has.
 * @param announcement The announcement; not to be read when the function gives false.
 * @return false for what is no announcement of this version of the protocol.
 */
bool ib_bridge_wire_decode_announcement(const uint8_t* bytes, size_t size, ib_bridge_announcement_t* announcement);

#endif /* IB_BRIDGE_WIRE_H */
