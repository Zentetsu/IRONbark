/*
 * connection.c — one connection with another bridge: messages in, messages out, on a socket that never waits.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 and §8.
 */
#include "connection/connection.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "error/error.h"
#include "status/status.h"

/** The least room asked for at each reception. */
#define RECEIVE_SIZE (64u * 1024u)
/** The most bytes received in one call. */
#define RECEIVE_MAX (1024u * 1024u)

/* ---- Helpers ---- */

/* Make room for `size` more bytes at the end. */
static bool make_room(ib_bridge_buffer_t* buffer, size_t size) {
    if (buffer->room - buffer->start - buffer->size >= size) return true;

    if (buffer->start > 0) {
        memmove(buffer->bytes, buffer->bytes + buffer->start, buffer->size);
        buffer->start = 0;
        if (buffer->room - buffer->size >= size) return true;
    }

    size_t wider = buffer->room * 2 > buffer->size + size ? buffer->room * 2 : buffer->size + size;
    uint8_t* moved = realloc(buffer->bytes, wider);
    if (!moved) return false;

    buffer->bytes = moved;
    buffer->room = wider;
    return true;
}

static void take(ib_bridge_buffer_t* buffer, size_t size) {
    buffer->size -= size;
    buffer->start = buffer->size ? buffer->start + size : 0;
}

static void append(ib_bridge_buffer_t* buffer, const void* bytes, size_t size) {
    if (size == 0) return;

    memcpy(buffer->bytes + buffer->start + buffer->size, bytes, size);
    buffer->size += size;
}

/* Keep a message to send, in two parts, with its signature when there is one, and send what can be. */
static void post(ib_bridge_connection_t* connection, const void* head, size_t head_size, const void* body, size_t body_size) {
    uint8_t signature[IB_BRIDGE_DIGEST_SIZE];
    size_t signature_size = connection->is_signed ? sizeof(signature) : 0;

    if (connection->is_broken) return;

    if (!make_room(&connection->out, head_size + body_size + signature_size)) {
        ib_bridge_connection_fail(connection, "not enough memory");
        return;
    }
    append(&connection->out, head, head_size);
    append(&connection->out, body, body_size);
    if (connection->is_signed) {
        ib_bridge_sign(&connection->sent, head, head_size, body, body_size, signature);
        append(&connection->out, signature, signature_size);
    }

    ib_bridge_connection_flush(connection);
}

/* ---- Internal API ---- */

ib_bridge_connection_t* ib_bridge_connection_new(int descriptor, const char* address, bool is_ours, int64_t deadline) {
    ib_bridge_connection_t* result = calloc(1, sizeof(*result));
    if (!result) {
        close(descriptor);
        return NULL;
    }

    result->descriptor = descriptor;
    snprintf(result->address, sizeof(result->address), "%s", address);
    result->state = is_ours ? IB_BRIDGE_CONNECTING : IB_BRIDGE_GREETING;
    result->is_ours = is_ours;
    result->deadline = deadline;
    return result;
}

void ib_bridge_connection_close(ib_bridge_connection_t* connection) {
    if (connection->descriptor >= 0) close(connection->descriptor);

    connection->descriptor = -1;
    connection->state = IB_BRIDGE_CLOSED;
    connection->is_broken = true;
    ib_bridge_wipe(&connection->sent, sizeof(connection->sent));
    ib_bridge_wipe(&connection->received, sizeof(connection->received));
    ib_bridge_wipe(connection->expected, sizeof(connection->expected));
}

void ib_bridge_connection_free(ib_bridge_connection_t* connection) {
    if (!connection) return;

    ib_bridge_connection_close(connection);
    free(connection->in.bytes);
    free(connection->out.bytes);
    free(connection);
}

void ib_bridge_connection_fail(ib_bridge_connection_t* connection, const char* why) {
    if (connection->is_broken) return;

    connection->is_broken = true;
    snprintf(connection->why, sizeof(connection->why), "%s", why);
}

void ib_bridge_connection_refuse(ib_bridge_connection_t* connection) {
    if (connection->is_broken) return;

    connection->is_refused = true;
    ib_bridge_connection_fail(connection, ib_last_error_message());
}

void ib_bridge_connection_greet(ib_bridge_connection_t* connection, uint64_t id, bool has_key, const char* group) {
    uint8_t hello[IB_BRIDGE_WIRE_HELLO_MAX];

    post(connection, hello, ib_bridge_wire_hello(hello, id, has_key ? connection->challenge : NULL, group), NULL, 0);
}

void ib_bridge_connection_prove(ib_bridge_connection_t* connection, const uint8_t proof[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE];

    post(connection, bytes, ib_bridge_wire_proof(bytes, proof), NULL, 0);
}

bool ib_bridge_connection_send(ib_bridge_connection_t* connection, ib_bridge_message_type_t type, const char* name, const void* body, size_t size) {
    uint8_t head[IB_BRIDGE_WIRE_HEAD_MAX];
    size_t head_size = ib_bridge_wire_head(head, type, name, size);

    if (head_size == 0) return false;

    post(connection, head, head_size, body, size);
    return true;
}

void ib_bridge_connection_ping(ib_bridge_connection_t* connection) {
    uint8_t ping[IB_BRIDGE_WIRE_NUMBER_SIZE];
    int64_t now = ib_status_now();

    if (ib_bridge_connection_is_busy(connection) && connection->pinged_at > connection->answered) return;

    /* Two PINGs never have the same number, even if the clock did not move. */
    connection->pinged_at = now > connection->pinged_at ? now : connection->pinged_at + 1;
    post(connection, ping, ib_bridge_wire_number(ping, IB_BRIDGE_PING, (uint64_t)connection->pinged_at), NULL, 0);
}

void ib_bridge_connection_asked(ib_bridge_connection_t* connection, uint64_t number) {
    connection->owes_answer = true;
    connection->asked = number;
    ib_bridge_connection_answer(connection);
}

void ib_bridge_connection_answer(ib_bridge_connection_t* connection) {
    uint8_t pong[IB_BRIDGE_WIRE_NUMBER_SIZE];

    if (!connection->owes_answer || ib_bridge_connection_is_busy(connection)) return;

    connection->owes_answer = false;
    post(connection, pong, ib_bridge_wire_number(pong, IB_BRIDGE_PONG, connection->asked), NULL, 0);
}

ib_err_t ib_bridge_connection_answered(ib_bridge_connection_t* connection, uint64_t number) {
    if (number <= (uint64_t)connection->answered || number > (uint64_t)connection->pinged_at) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "the answer to a ping that was not sent");

    int64_t round_trip = ib_status_now() - (int64_t)number;
    connection->answered = (int64_t)number;
    connection->round_trip = round_trip > 0 ? round_trip : 1;
    return IB_OK;
}

void ib_bridge_connection_flush(ib_bridge_connection_t* connection) {
    ib_bridge_buffer_t* out = &connection->out;

    while (!connection->is_broken && out->size > 0) {
        ptrdiff_t sent = ib_bridge_net_send(connection->descriptor, out->bytes + out->start, out->size);

        if (sent < 0) ib_bridge_connection_fail(connection, "the connection is lost");
        if (sent <= 0) return;
        take(out, (size_t)sent);
    }
}

bool ib_bridge_connection_is_busy(const ib_bridge_connection_t* connection) { return connection->is_broken || connection->out.size > IB_BRIDGE_CONNECTION_WAITING_MAX; }

void ib_bridge_connection_receive(ib_bridge_connection_t* connection) {
    ib_bridge_buffer_t* in = &connection->in;
    size_t total = 0;

    while (!connection->is_broken && !connection->has_ended && total < RECEIVE_MAX) {
        if (!make_room(in, RECEIVE_SIZE)) {
            ib_bridge_connection_fail(connection, "not enough memory");
            return;
        }

        size_t received = ib_bridge_net_receive(connection->descriptor, in->bytes + in->start + in->size, in->room - in->start - in->size, &connection->has_ended, &connection->is_lost);
        if (received == 0) return;
        in->size += received;
        total += received;
        if (!connection->is_signed) connection->heard_at = ib_status_now(); /* otherwise once it is known to be from the peer */
    }
}

bool ib_bridge_connection_next(ib_bridge_connection_t* connection, ib_bridge_message_t* message) {
    size_t used = 0;
    size_t whole = 0;
    size_t signature_size = connection->is_signed ? IB_BRIDGE_DIGEST_SIZE : 0;

    if (connection->is_broken || connection->in.size == 0) return false;

    const uint8_t* bytes = connection->in.bytes + connection->in.start;
    ib_err_t err = ib_bridge_wire_measure(bytes, connection->in.size, &whole);
    if (err == IB_OK && connection->is_signed) {
        if (whole == 0 || connection->in.size < whole + signature_size) return false;
        if (ib_bridge_signature_is_right(&connection->received, bytes, whole, bytes + whole))
            connection->heard_at = ib_status_now();
        else
            err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a message with a wrong signature");
    }
    if (err == IB_OK) err = ib_bridge_wire_decode(bytes, connection->in.size, message, &used);
    if (err == IB_OK && connection->state == IB_BRIDGE_GREETING && bytes[0] != IB_BRIDGE_HELLO) err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "no greeting");
    if (err == IB_OK && connection->state == IB_BRIDGE_PROVING && bytes[0] != IB_BRIDGE_PROOF) err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "no proof of the key");
    if (err != IB_OK) {
        ib_bridge_connection_refuse(connection);
        return false;
    }
    if (used == 0) return false;

    take(&connection->in, used + signature_size); /* the bytes stay where they are until the next reception */
    return true;
}
