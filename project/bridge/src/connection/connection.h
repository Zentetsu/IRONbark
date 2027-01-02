/*
 * connection.h — one connection with another bridge: messages in, messages out, on a socket that never waits.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 and §8.
 * Internal: not installed.
 *
 * A connection that fails, or whose peer breaks the protocol, is only marked (is_broken): the module link closes it once
 * nobody is using it. Every function may be called on a broken connection, and then does nothing.
 */
#ifndef IB_BRIDGE_CONNECTION_H
#define IB_BRIDGE_CONNECTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"
#include "net/net.h"
#include "proof/proof.h"
#include "wire/wire.h"

/* ---- Defines ---- */

/** While more than this waits to be sent to a peer, 1 MiB, no new value is read for it. */
#define IB_BRIDGE_CONNECTION_WAITING_MAX (1024u * 1024u)

/* ---- Types ---- */

typedef enum {
    IB_BRIDGE_CONNECTING, /* started by this bridge, not made yet */
    IB_BRIDGE_GREETING,   /* made; the HELLO of the peer is waited for */
    IB_BRIDGE_PROVING,    /* the two bridges have a key; the PROOF of the peer is waited for */
    IB_BRIDGE_READY,      /* the two bridges talk */
    IB_BRIDGE_CLOSED      /* to be forgotten */
} ib_bridge_connection_state_t;

/** Bytes that come in at the end and leave at the start. */
typedef struct {
    uint8_t* bytes;
    size_t start; /* where the first one is */
    size_t size;  /* how many there are */
    size_t room;
} ib_bridge_buffer_t;

typedef struct {
    int descriptor;
    char address[IB_BRIDGE_NET_TEXT_SIZE];
    ib_bridge_connection_state_t state;
    bool is_ours;     /* this bridge started it */
    uint64_t peer_id; /* of the other bridge, as its HELLO says: not to be trusted before the connection is ready */
    int64_t deadline; /* when it must be ready, in milliseconds */

    /* The key of the group; not used without one. */
    uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE]; /* sent in the HELLO of this bridge */
    uint8_t expected[IB_BRIDGE_DIGEST_SIZE];          /* the proof that the peer must give */
    bool is_key_refused;                              /* refused because of the key */
    bool is_signed;                                   /* the PROOF of the peer is right: every message from here on is signed */
    ib_bridge_signer_t sent;                          /* what signs the messages of this bridge */
    ib_bridge_signer_t received;                      /* what signs those of the peer */

    /* Times of ib_status_now, in nanoseconds. */
    int64_t heard_at;    /* when something last came from the peer; when it is signed, something whole and right */
    int64_t pinged_at;   /* when the last PING was sent: also its number; 0: none */
    int64_t answered;    /* the number of the last PING that was answered; 0: none */
    int64_t round_trip;  /* the last one measured, at least 1; 0: none yet */
    int64_t ping_due_at; /* when the next PING is sent, in milliseconds */
    bool owes_answer;    /* a PING of the peer waits for its PONG */
    uint64_t asked;      /* the number of this PING: the last one that came */

    bool has_ended;  /* the peer will send nothing more */
    bool is_lost;    /* and it did not close the connection: the system gave it up */
    bool is_broken;  /* to close */
    bool is_refused; /* broken because of what the peer said, not because the network failed */
    char why[160];   /* it is broken */

    ib_bridge_buffer_t in;
    ib_bridge_buffer_t out;
} ib_bridge_connection_t;

/* ---- Functions ---- */

/**
 * Make a connection of a socket.
 * @param descriptor The socket; closed with the connection, and at once when the function fails.
 * @param address Where the peer is.
 * @param is_ours Whether this bridge started it: it is then CONNECTING, otherwise GREETING.
 * @param deadline When it must be ready.
 * @return NULL when there is not enough memory.
 */
ib_bridge_connection_t* ib_bridge_connection_new(int descriptor, const char* address, bool is_ours, int64_t deadline);

/** Close the socket and wipe the secrets; the connection is then CLOSED and can still be looked at. */
void ib_bridge_connection_close(ib_bridge_connection_t* connection);

/** End a connection. NULL is accepted. */
void ib_bridge_connection_free(ib_bridge_connection_t* connection);

/** Mark a connection as failed. The first reason is kept. */
void ib_bridge_connection_fail(ib_bridge_connection_t* connection, const char* why);

/** Mark a connection as refused, for the reason in ib_last_error_message. The first reason is kept. */
void ib_bridge_connection_refuse(ib_bridge_connection_t* connection);

/** Send the HELLO of this bridge, with the challenge of the connection when the bridge has a key. */
void ib_bridge_connection_greet(ib_bridge_connection_t* connection, uint64_t id, bool has_key, const char* group);

/** Send the PROOF of this bridge. */
void ib_bridge_connection_prove(ib_bridge_connection_t* connection, const uint8_t proof[IB_BRIDGE_DIGEST_SIZE]);

/**
 * Send a message, or keep it until the socket takes it.
 * @param type One that is about a topic.
 * @param name The name of the topic.
 * @param body What follows it; NULL for none.
 * @param size The size of the body.
 * @return false for a message too long: it is not sent, and the connection is as it was.
 */
bool ib_bridge_connection_send(ib_bridge_connection_t* connection, ib_bridge_message_type_t type, const char* name, const void* body, size_t size);

/**
 * Send a PING. Its number is the time: the answer then says when it was sent. When too much waits for the peer, one PING
 * only waits behind it: it measures how long the values take, and a peer that reads nothing does not pile up others.
 */
void ib_bridge_connection_ping(ib_bridge_connection_t* connection);

/** A PING came: it is answered at once, or by ib_bridge_connection_answer once less waits for the peer. */
void ib_bridge_connection_asked(ib_bridge_connection_t* connection, uint64_t number);

/** Answer the last PING that came, if it is not done and if not too much waits for the peer. */
void ib_bridge_connection_answer(ib_bridge_connection_t* connection);

/**
 * A PONG came: measure the round trip.
 * @return IB_ERR_INVALID_ARGUMENT when it answers no PING that waits for an answer: the connection is to close.
 */
ib_err_t ib_bridge_connection_answered(ib_bridge_connection_t* connection, uint64_t number);

/** Send what waits, as much as the socket takes. */
void ib_bridge_connection_flush(ib_bridge_connection_t* connection);

/** Tell whether too much waits for this peer to read new values for it. Also true of a broken connection. */
bool ib_bridge_connection_is_busy(const ib_bridge_connection_t* connection);

/** Receive what is there; about 1 MiB at most, so that a fast peer does not keep the others waiting. */
void ib_bridge_connection_receive(ib_bridge_connection_t* connection);

/**
 * Take the next message received. What is no message breaks the connection, and so does, from its first byte, any message
 * but a HELLO while the HELLO is waited for, and any but a PROOF while the PROOF is: a stranger makes nothing grow. When the
 * messages are signed, the signature is checked before anything of the message is used but its type and its length, which say
 * where it ends; a wrong one breaks the connection.
 * @param message The message; its body is good until the next ib_bridge_connection_receive.
 * @return false when there is none.
 */
bool ib_bridge_connection_next(ib_bridge_connection_t* connection, ib_bridge_message_t* message);

#endif /* IB_BRIDGE_CONNECTION_H */
