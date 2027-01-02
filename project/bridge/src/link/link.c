/*
 * link.c — the bridge itself: links this machine to other bridges, and does its work one round at a time.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 to §8.
 */
#include "link/link.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "connection/connection.h"
#include "discovery/discovery.h"
#include "error/error.h"
#include "exports/exports.h"
#include "file/file.h"
#include "imports/imports.h"
#include "measures/measures.h"
#include "net/net.h"
#include "proof/proof.h"
#include "requests/requests.h"

/** The most datagrams taken in a round: a flood of them does not keep the peers waiting. */
#define HEARD_MAX 64

/** A peer given by the user: this bridge connects to it, again and again. */
typedef struct {
    ib_bridge_address_t address;
    struct sockaddr_in found; /* its address, once it is known */
    bool is_found;

    ib_bridge_connection_t* connection; /* NULL: none now */
    int64_t next_try;
    uint64_t id;       /* of the bridge that was there last; 0: not known */
    bool is_ourself;   /* the address is the one of this bridge: not tried again */
    char refused[160]; /* the last reason told: the same one is not told at each try */
} peer_t;

/** A bridge of the group that was heard: this bridge connects to it when it hears it, and not by itself. */
typedef struct {
    uint64_t id; /* 0: a free place */
    int64_t heard_at;

    ib_bridge_connection_t* connection; /* the one made because it was heard; NULL: none now */
    int64_t next_try;
    char refused[160]; /* as for a peer */
} found_t;

struct ib_bridge {
    char group[IB_NAME_MAX_LENGTH + 1];
    uint64_t id;
    ib_bridge_reporter_t reporter;

    uint8_t key[IB_BRIDGE_KEY_MAX];
    size_t key_size; /* 0: no key */
    int random;      /* where the challenges are read, when there is a key; -1: none */

    int listener;
    uint16_t port;
    int64_t listen_again_at; /* after an accept that the system refused; 0: now */

    peer_t* peers;
    size_t peer_count;
    ib_bridge_discovery_t* discovery; /* NULL: none */
    found_t found[IB_BRIDGE_FOUND_MAX];
    char refused[IB_BRIDGE_NET_TEXT_SIZE + 160]; /* the last refusal of a connection that came: its machine and why */
    uint64_t key_refused[IB_BRIDGE_REFUSED_MAX]; /* the ids of the bridges told as refused for their key; 0: a free place */
    size_t next_key_refused;                     /* the place of the next one */

    ib_bridge_connection_t* connections[IB_BRIDGE_CONNECTIONS_MAX];
    size_t connection_count;

    ib_bridge_requests_t* requests;
    ib_bridge_measures_t* measures;
    ib_bridge_imports_t* imports;
    ib_bridge_exports_t* exports;
    int64_t next_requests; /* when the request list is read */
    int64_t next_topics;   /* when the sources and the copies are read, and the status written */
};

/* ---- Helpers ---- */

/* The time in milliseconds, from a clock that nobody sets. */
static int64_t now_ms(void) {
    struct timespec now = {0};

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int open_random(void) { return open("/dev/urandom", O_RDONLY | O_CLOEXEC); }

/* Fill bytes with random ones; false when the system gives none. */
static bool read_random(int random, void* bytes, size_t size) {
    uint8_t* at = bytes;

    while (random >= 0 && size > 0) {
        ssize_t count = read(random, at, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        at += count;
        size -= (size_t)count;
    }
    return size == 0;
}

/* A number that no other bridge has: random, never 0. */
static uint64_t new_id(void) {
    uint64_t id = 0;
    int random = open_random();

    if (!read_random(random, &id, sizeof(id))) id = 0;
    if (random >= 0) close(random);
    if (id == 0) {
        struct timespec now = {0};
        clock_gettime(CLOCK_REALTIME, &now);
        id = ((uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec) ^ ((uint64_t)getpid() << 40);
    }
    return id ? id : 1;
}

static peer_t* peer_of(ib_bridge_t* bridge, const ib_bridge_connection_t* connection) {
    for (size_t i = 0; i < bridge->peer_count; i++) {
        if (bridge->peers[i].connection == connection) return &bridge->peers[i];
    }
    return NULL;
}

static found_t* found_of(ib_bridge_t* bridge, const ib_bridge_connection_t* connection) {
    for (size_t i = 0; i < IB_BRIDGE_FOUND_MAX; i++) {
        if (bridge->found[i].connection == connection) return &bridge->found[i];
    }
    return NULL;
}

/* The connection with a bridge, when the two talk; `but` is not looked at. A connection that has still to prove the key is
 * none: anyone may give the id of another bridge in a HELLO. */
static ib_bridge_connection_t* linked_to(const ib_bridge_t* bridge, uint64_t id, const ib_bridge_connection_t* but) {
    for (size_t i = 0; i < bridge->connection_count; i++) {
        ib_bridge_connection_t* connection = bridge->connections[i];
        if (connection != but && connection->state == IB_BRIDGE_READY && !connection->is_broken && connection->peer_id == id) return connection;
    }
    return NULL;
}

/* Tell whether a bridge was told as refused for its key already, and remember it. It may come back each second, by the
 * connections of the two sides, and among others that do the same. */
static bool is_key_refusal_known(ib_bridge_t* bridge, uint64_t id) {
    for (size_t i = 0; i < IB_BRIDGE_REFUSED_MAX; i++) {
        if (bridge->key_refused[i] == id) return true;
    }
    bridge->key_refused[bridge->next_key_refused] = id;
    bridge->next_key_refused = (bridge->next_key_refused + 1) % IB_BRIDGE_REFUSED_MAX;
    return false;
}

/* Tell that a peer is refused; once, when it comes back each second for the same reason. */
static void report_refused(ib_bridge_t* bridge, const ib_bridge_connection_t* connection) {
    peer_t* peer = peer_of(bridge, connection);
    found_t* found = found_of(bridge, connection);
    char* last = peer ? peer->refused : found ? found->refused : NULL;

    if (connection->is_key_refused && is_key_refusal_known(bridge, connection->peer_id)) return;

    if (last) {
        if (strcmp(last, connection->why) == 0) return;
        snprintf(last, sizeof(connection->why), "%s", connection->why);
    } else {
        /* Its port is another one each time. */
        char refused[sizeof(bridge->refused)];
        snprintf(refused, sizeof(refused), "%.*s %s", (int)strcspn(connection->address, ":"), connection->address, connection->why);
        if (strcmp(bridge->refused, refused) == 0) return;
        memcpy(bridge->refused, refused, sizeof(refused));
    }
    ib_bridge_report(&bridge->reporter, IB_BRIDGE_EVENT_PEER_REFUSED, NULL, connection->address, connection->why);
}

/* Close a connection and everything that depends on it, at once. It is freed by forget_closed. */
static void lose(ib_bridge_t* bridge, ib_bridge_connection_t* connection, int64_t now) {
    peer_t* peer = peer_of(bridge, connection);
    found_t* found = found_of(bridge, connection);

    if (connection->state == IB_BRIDGE_CLOSED) return;

    if (connection->state == IB_BRIDGE_READY) {
        ib_bridge_imports_remove_peer(bridge->imports, connection);
        ib_bridge_exports_remove_peer(bridge->exports, connection);
        ib_bridge_report(&bridge->reporter, IB_BRIDGE_EVENT_PEER_DISCONNECTED, NULL, connection->address, connection->why);
    } else if (connection->is_refused) {
        report_refused(bridge, connection);
    }

    if (peer) {
        peer->connection = NULL;
        peer->next_try = now + IB_BRIDGE_RETRY_MS;
    }
    if (found) found->connection = NULL; /* connected to again when it is heard again */
    ib_bridge_connection_close(connection);
}

/* Close the connections that were marked as broken, and free the closed ones. */
static void forget_broken(ib_bridge_t* bridge, int64_t now) {
    size_t kept = 0;

    for (size_t i = 0; i < bridge->connection_count; i++) {
        if (bridge->connections[i]->is_broken) lose(bridge, bridge->connections[i], now);
    }
    for (size_t i = 0; i < bridge->connection_count; i++) {
        ib_bridge_connection_t* connection = bridge->connections[i];

        if (connection->state == IB_BRIDGE_CLOSED)
            ib_bridge_connection_free(connection);
        else
            bridge->connections[kept++] = connection;
    }
    bridge->connection_count = kept;
}

static ib_bridge_connection_t* add_connection(ib_bridge_t* bridge, int descriptor, const char* address, bool is_ours, int64_t now) {
    if (bridge->connection_count == IB_BRIDGE_CONNECTIONS_MAX) {
        close(descriptor);
        return NULL;
    }

    ib_bridge_connection_t* connection = ib_bridge_connection_new(descriptor, address, is_ours, now + IB_BRIDGE_GREETING_MS);
    if (connection) bridge->connections[bridge->connection_count++] = connection;
    return connection;
}

/* Connect to the peers that are to be tried now. One that is linked already, by a connection it started, is left. */
static void connect_to_peers(ib_bridge_t* bridge, int64_t now) {
    for (size_t i = 0; i < bridge->peer_count; i++) {
        peer_t* peer = &bridge->peers[i];
        char text[IB_BRIDGE_NET_TEXT_SIZE];

        if (peer->connection || peer->is_ourself || now < peer->next_try) continue;

        peer->next_try = now + IB_BRIDGE_RETRY_MS;
        if (peer->id != 0 && linked_to(bridge, peer->id, NULL)) continue;

        if (!peer->is_found) peer->is_found = ib_bridge_net_find(&peer->address, &peer->found);
        if (!peer->is_found) {
            peer->next_try = now_ms() + IB_BRIDGE_RETRY_NAME_MS;
            continue;
        }

        int descriptor = ib_bridge_net_connect(&peer->found, text);
        if (descriptor >= 0) peer->connection = add_connection(bridge, descriptor, text, true, now);
    }
}

/* What is known of a bridge that is heard. The first time, it is told; NULL when there is no place for it. */
static found_t* remember(ib_bridge_t* bridge, const ib_bridge_heard_t* heard, int64_t now) {
    found_t* place = NULL;
    char text[IB_BRIDGE_NET_TEXT_SIZE];

    for (size_t i = 0; i < IB_BRIDGE_FOUND_MAX; i++) {
        found_t* found = &bridge->found[i];

        if (found->id == heard->id) {
            found->heard_at = now;
            return found;
        }
        /* A bridge that starts again has another id: the places of those that are silent are taken again. */
        bool is_free = found->id == 0 || (!found->connection && now - found->heard_at > ib_bridge_discovery_silence(bridge->discovery));
        if (is_free && (!place || found->id == 0)) place = found;
    }
    if (!place) return NULL;

    *place = (found_t){.id = heard->id, .heard_at = now};
    ib_bridge_net_text(&heard->address, text);
    ib_bridge_report(&bridge->reporter, IB_BRIDGE_EVENT_FOUND, NULL, text, NULL);
    return place;
}

/* Tell whether a bridge that is heard is a peer given by the user, which is connected to without being heard. */
static bool is_given(const ib_bridge_t* bridge, const ib_bridge_heard_t* heard) {
    for (size_t i = 0; i < bridge->peer_count; i++) {
        const peer_t* peer = &bridge->peers[i];

        if (peer->is_ourself) continue;
        if (peer->connection && peer->id == heard->id) return true;
        if (peer->is_found && peer->found.sin_addr.s_addr == heard->address.sin_addr.s_addr && peer->found.sin_port == heard->address.sin_port) return true;
    }
    return false;
}

/* Connect to the bridges that are heard, but those that are linked already or about to be. */
static void hear_bridges(ib_bridge_t* bridge, int64_t now) {
    ib_bridge_heard_t heard;
    char text[IB_BRIDGE_NET_TEXT_SIZE];

    for (int i = 0; i < HEARD_MAX && ib_bridge_discovery_hear(bridge->discovery, &heard); i++) {
        if (heard.id == 0) continue;

        found_t* found = remember(bridge, &heard, now);
        if (!found || found->connection || now < found->next_try) continue;
        if (linked_to(bridge, heard.id, NULL) || is_given(bridge, &heard)) continue;

        found->next_try = now + IB_BRIDGE_RETRY_MS;
        int descriptor = ib_bridge_net_connect(&heard.address, text);
        if (descriptor >= 0) found->connection = add_connection(bridge, descriptor, text, true, now);
    }
}

/* Send the HELLO of this bridge. */
static void greet(ib_bridge_t* bridge, ib_bridge_connection_t* connection) {
    bool has_key = bridge->key_size > 0;

    if (has_key && !read_random(bridge->random, connection->challenge, sizeof(connection->challenge))) {
        ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "the system gives no random numbers");
        ib_bridge_connection_refuse(connection);
        return;
    }
    ib_bridge_connection_greet(connection, bridge->id, has_key, bridge->group);
}

static void accept_connections(ib_bridge_t* bridge, int64_t now) {
    for (;;) {
        char text[IB_BRIDGE_NET_TEXT_SIZE];
        bool failed = false;

        int descriptor = ib_bridge_net_accept(bridge->listener, text, &failed);
        if (failed) bridge->listen_again_at = now + IB_BRIDGE_RETRY_MS; /* it would fail again at once */
        if (descriptor < 0) return;

        ib_bridge_connection_t* connection = add_connection(bridge, descriptor, text, false, now);
        if (connection) greet(bridge, connection);
    }
}

/* The peer may be talked to: from now on the two bridges talk, unless they do by another connection. What its HELLO said
 * is used from here on only: with a key, it is proven. */
static void welcome(ib_bridge_t* bridge, ib_bridge_connection_t* connection, int64_t now) {
    peer_t* peer = peer_of(bridge, connection);
    found_t* found = found_of(bridge, connection);
    uint64_t id = connection->peer_id;

    if (peer) {
        peer->id = id;
        peer->refused[0] = '\0';
    }
    if (found) found->refused[0] = '\0';
    for (size_t i = 0; i < IB_BRIDGE_REFUSED_MAX; i++) {
        if (bridge->key_refused[i] == id) bridge->key_refused[i] = 0;
    }

    /* Each of the two connected to the other: both keep the connection that the smaller id started. When one bridge
     * started the two (a peer given twice), the first one stays. */
    ib_bridge_connection_t* other = linked_to(bridge, id, connection);
    if (other) {
        bool keep_ours = bridge->id < id;

        if (other->is_ours == connection->is_ours || other->is_ours == keep_ours) {
            ib_bridge_connection_fail(connection, "linked already");
            return;
        }
        ib_bridge_connection_fail(other, "the other connection with this bridge is kept");
        lose(bridge, other, now); /* now: its copies must be gone when this one brings the same topics */
    }

    connection->state = IB_BRIDGE_READY;
    ib_bridge_report(&bridge->reporter, IB_BRIDGE_EVENT_PEER_CONNECTED, NULL, connection->address, NULL);
    ib_bridge_imports_add_peer(bridge->imports, connection);
}

/* Refuse a peer because of the key. */
static void refuse_key(ib_bridge_connection_t* connection, const char* why) {
    ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "%s", why);
    connection->is_key_refused = true;
    ib_bridge_connection_refuse(connection);
}

/* The HELLO of a peer came. Without a key it is welcome, unless it is one not to talk to; with one, each side proves first
 * that it has the key. */
static void meet(ib_bridge_t* bridge, ib_bridge_connection_t* connection, const ib_bridge_message_t* hello, int64_t now) {
    peer_t* peer = peer_of(bridge, connection);
    bool has_key = bridge->key_size > 0;

    if (strcmp(hello->name, bridge->group) != 0) {
        ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "it is of the group '%s'", hello->name);
        ib_bridge_connection_refuse(connection);
        return;
    }
    if (hello->id == bridge->id) {
        ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "it is this bridge itself");
        if (peer) {
            peer->is_ourself = !has_key; /* with a key, what is not proven stops no peer for good: tried again, told once */
            ib_bridge_connection_refuse(connection);
        } else {
            ib_bridge_connection_fail(connection, ib_last_error_message()); /* told once, by the other end */
        }
        return;
    }

    connection->peer_id = hello->id;
    if (hello->has_key != has_key) {
        refuse_key(connection, has_key ? "it has no key, and this bridge has one" : "it has a key, and this bridge has none");
        return;
    }
    if (!has_key) {
        welcome(bridge, connection, now);
        return;
    }

    const ib_bridge_side_t ourself = {.id = bridge->id, .challenge = connection->challenge};
    const ib_bridge_side_t other = {.id = hello->id, .challenge = hello->challenge};
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];

    ib_bridge_proof(bridge->key, bridge->key_size, &other, &ourself, bridge->group, connection->expected);
    ib_bridge_proof(bridge->key, bridge->key_size, &ourself, &other, bridge->group, proof);
    ib_bridge_signers(bridge->key, bridge->key_size, &ourself, &other, bridge->group, &connection->sent, &connection->received);
    connection->state = IB_BRIDGE_PROVING;
    ib_bridge_connection_prove(connection, proof);
}

/* The PROOF of a peer came. It is the last message without a signature, and ours was the last one sent without. */
static void check_proof(ib_bridge_t* bridge, ib_bridge_connection_t* connection, const ib_bridge_message_t* proof, int64_t now) {
    if (!ib_bridge_digest_is_same(proof->body, connection->expected)) {
        refuse_key(connection, "it has another key");
        return;
    }
    connection->is_signed = true;
    welcome(bridge, connection, now);
}

/* A PONG came; the first one of a peer is told. */
static ib_err_t measure(ib_bridge_t* bridge, ib_bridge_connection_t* connection, uint64_t number) {
    bool is_first = connection->round_trip == 0;

    ib_err_t err = ib_bridge_connection_answered(connection, number);
    if (err == IB_OK && is_first && bridge->reporter.on_event) {
        ib_bridge_event_t event = {.kind = IB_BRIDGE_EVENT_ROUND_TRIP, .peer = connection->address, .round_trip = connection->round_trip};
        bridge->reporter.on_event(&event, bridge->reporter.user_data);
    }
    return err;
}

static void handle_message(ib_bridge_t* bridge, ib_bridge_connection_t* connection, const ib_bridge_message_t* message, int64_t now) {
    ib_err_t err = IB_OK;
    bool taken = false;

    switch (message->type) {
        case IB_BRIDGE_WANT:
            ib_bridge_imports_peer_wants(bridge->imports, connection, message->name);
            err = ib_bridge_exports_want(bridge->exports, connection, message->name);
            break;
        case IB_BRIDGE_DROP:
            ib_bridge_exports_drop(bridge->exports, connection, message->name);
            break;
        case IB_BRIDGE_DEFINITION:
            err = ib_bridge_imports_definition(bridge->imports, connection, message);
            break;
        case IB_BRIDGE_GONE:
            err = ib_bridge_imports_gone(bridge->imports, connection, message);
            break;
        case IB_BRIDGE_VALUES:
            err = ib_bridge_imports_values(bridge->imports, connection, message, now, &taken);
            if (err == IB_OK && !taken) err = ib_bridge_exports_values(bridge->exports, connection, message);
            break;
        case IB_BRIDGE_PING:
            ib_bridge_connection_asked(connection, message->number);
            break;
        case IB_BRIDGE_PONG:
            err = measure(bridge, connection, message->number);
            break;
        case IB_BRIDGE_PROOF:
            err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a proof of the key that was not asked for");
            break;
        default:
            err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a second greeting");
            break;
    }
    if (err != IB_OK) ib_bridge_connection_refuse(connection);
}

/* Something happened on the socket of a connection. */
static void serve(ib_bridge_t* bridge, ib_bridge_connection_t* connection, short events, int64_t now) {
    ib_bridge_message_t message;

    if (connection->is_broken) return; /* by what another connection brought in this round */

    if (connection->state == IB_BRIDGE_CONNECTING) {
        if (!ib_bridge_net_is_connected(connection->descriptor)) {
            ib_bridge_connection_fail(connection, "no bridge there");
            return;
        }
        connection->state = IB_BRIDGE_GREETING;
        greet(bridge, connection);
        return;
    }

    if (events & POLLOUT) ib_bridge_connection_flush(connection);
    if (!(events & (POLLIN | POLLHUP | POLLERR))) return;

    ib_bridge_connection_receive(connection);
    while (ib_bridge_connection_next(connection, &message)) {
        if (connection->state == IB_BRIDGE_GREETING)
            meet(bridge, connection, &message, now);
        else if (connection->state == IB_BRIDGE_PROVING)
            check_proof(bridge, connection, &message, now);
        else
            handle_message(bridge, connection, &message, now);
    }
    /* What it sent before it closed was still read. */
    if (connection->has_ended) ib_bridge_connection_fail(connection, connection->is_lost ? "the connection is lost" : "closed by the peer");
}

/* Read the request list and tell the imports. */
static ib_err_t read_requests(ib_bridge_t* bridge) {
    ib_bridge_wanted_t wanted = {0};

    ib_err_t err = ib_bridge_requests_read(bridge->requests, &wanted);
    if (err == IB_OK) ib_bridge_imports_want(bridge->imports, &wanted);
    return err;
}

/* Send to each peer the PING that is due, and the answer that could not be sent before. Before the topics are read: what
 * they bring waits behind. */
static void ping_peers(ib_bridge_t* bridge, int64_t now) {
    for (size_t i = 0; i < bridge->connection_count; i++) {
        ib_bridge_connection_t* connection = bridge->connections[i];

        if (connection->state != IB_BRIDGE_READY) continue;
        ib_bridge_connection_answer(connection);

        if (now < connection->ping_due_at) continue;
        ib_bridge_connection_ping(connection);
        connection->ping_due_at = now + IB_BRIDGE_PING_PERIOD_MS;
    }
}

static void publish_measures(ib_bridge_t* bridge) {
    /* A value waits for a round at most, before it is read and sent. */
    const int64_t wait = (int64_t)IB_BRIDGE_TOPICS_PERIOD_MS * 1000000;

    ib_bridge_imports_measure(bridge->imports, bridge->measures, wait);
    ib_bridge_exports_measure(bridge->exports, bridge->measures, wait);
    ib_bridge_measures_publish(bridge->measures);
}

/* How long the sockets may be waited for: until the next thing to do. */
static int wait_of(const ib_bridge_t* bridge, int timeout_ms, int64_t now) {
    int64_t until = now + (timeout_ms > 0 ? timeout_ms : 0);

    if (bridge->next_requests < until) until = bridge->next_requests;
    if (bridge->listen_again_at != 0 && bridge->listen_again_at < until) until = bridge->listen_again_at;
    if (!(ib_bridge_imports_is_empty(bridge->imports) && ib_bridge_exports_is_empty(bridge->exports)) && bridge->next_topics < until) until = bridge->next_topics;

    if (bridge->discovery && ib_bridge_discovery_due_at(bridge->discovery) < until) until = ib_bridge_discovery_due_at(bridge->discovery);

    for (size_t i = 0; i < bridge->peer_count; i++) {
        const peer_t* peer = &bridge->peers[i];
        if (!peer->connection && !peer->is_ourself && peer->next_try < until) until = peer->next_try;
    }
    for (size_t i = 0; i < bridge->connection_count; i++) {
        const ib_bridge_connection_t* connection = bridge->connections[i];
        int64_t next = connection->state == IB_BRIDGE_READY ? connection->ping_due_at : connection->deadline;
        if (next < until) until = next;
    }

    return until > now ? (int)(until - now) : 0;
}

/* Start to announce this bridge and to hear the others. Without the port the bridge goes on: its peers can be given. */
static void open_discovery(ib_bridge_t* bridge, uint16_t port) {
    ib_bridge_announcement_t own = {.id = bridge->id, .port = bridge->port};
    ib_bridge_event_t event = {.kind = IB_BRIDGE_EVENT_DISCOVERY, .port = port};

    if (!bridge->discovery) return;
    memcpy(own.group, bridge->group, sizeof(own.group));

    if (ib_bridge_discovery_open(bridge->discovery, port, &own) == IB_OK) {
        event.port = ib_bridge_discovery_real_port(bridge->discovery);
    } else {
        event.kind = IB_BRIDGE_EVENT_DISCOVERY_FAILED;
        event.why = ib_last_error_message();
        ib_bridge_discovery_free(bridge->discovery);
        bridge->discovery = NULL;
    }
    if (bridge->reporter.on_event) bridge->reporter.on_event(&event, bridge->reporter.user_data);
}

/* ---- Internal API ---- */

ib_err_t ib_bridge_start(const ib_bridge_options_t* options, ib_bridge_t** bridge) {
    ib_error_clear_message();

    if (!ib_file_name_is_valid(options->group)) return ib_error_refuse(IB_ERR_INVALID_NAME, "'%s' is not a valid name of a group", options->group ? options->group : "");
    if ((options->key != NULL) != (options->key_size > 0) || options->key_size > IB_BRIDGE_KEY_MAX)
        return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "The key of the group has 1 to %d bytes", IB_BRIDGE_KEY_MAX);

    ib_bridge_t* result = calloc(1, sizeof(*result));
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The bridge: not enough memory");

    result->listener = -1;
    result->random = -1;
    result->id = new_id();
    result->reporter = (ib_bridge_reporter_t){.on_event = options->on_event, .user_data = options->user_data};
    snprintf(result->group, sizeof(result->group), "%s", options->group);

    ib_err_t err = IB_OK;
    result->peers = calloc(options->peer_count ? options->peer_count : 1, sizeof(*result->peers));
    result->imports = ib_bridge_imports_new(&result->reporter);
    result->exports = ib_bridge_exports_new(&result->reporter, result->imports);
    if (!result->peers || !result->imports || !result->exports) err = ib_error_refuse(IB_ERR_NO_MEMORY, "The bridge: not enough memory");

    for (size_t i = 0; err == IB_OK && i < options->peer_count; i++) {
        err = ib_bridge_net_parse(options->peers[i], IB_BRIDGE_DEFAULT_PORT, &result->peers[i].address);
        result->peer_count = i + 1;
    }
    if (err == IB_OK && options->discovery) err = ib_bridge_discovery_new(options->announce_to, options->announce_to_count, options->announce_period_ms, &result->discovery);

    if (err == IB_OK && options->key_size > 0) {
        uint8_t byte = 0;

        memcpy(result->key, options->key, options->key_size);
        result->key_size = options->key_size;
        result->random = open_random(); /* kept open: a challenge is there also when too many files are open */
        if (!read_random(result->random, &byte, 1)) err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "The key can't be used: the system gives no random numbers (/dev/urandom)");
    }

    /* The list first: a second bridge on a machine is told so, and not that its port is taken. */
    if (err == IB_OK) err = ib_bridge_requests_start(&result->requests);
    if (err == IB_OK) err = ib_bridge_measures_start(&result->measures);
    if (err == IB_OK) err = ib_bridge_net_listen(options->port, &result->listener, &result->port);
    if (err != IB_OK) {
        ib_bridge_stop(result);
        return err;
    }

    *bridge = result;

    if (result->reporter.on_event) {
        ib_bridge_event_t event = {.kind = IB_BRIDGE_EVENT_LISTENING, .port = result->port};
        result->reporter.on_event(&event, result->reporter.user_data);
    }
    open_discovery(result, options->discovery_port);
    return IB_OK;
}

void ib_bridge_stop(ib_bridge_t* bridge) {
    if (!bridge) return;

    ib_bridge_exports_free(bridge->exports);
    ib_bridge_imports_free(bridge->imports);
    for (size_t i = 0; i < bridge->connection_count; i++) ib_bridge_connection_free(bridge->connections[i]);
    if (bridge->listener >= 0) close(bridge->listener);
    ib_bridge_discovery_free(bridge->discovery);
    ib_bridge_measures_stop(bridge->measures);
    ib_bridge_requests_stop(bridge->requests); /* last: a bridge that starts now finds the other names free */
    if (bridge->random >= 0) close(bridge->random);
    free(bridge->peers);
    ib_bridge_wipe(bridge->key, sizeof(bridge->key));
    free(bridge);
}

uint16_t ib_bridge_port(const ib_bridge_t* bridge) { return bridge->port; }

uint16_t ib_bridge_discovery_port(const ib_bridge_t* bridge) { return bridge->discovery ? ib_bridge_discovery_real_port(bridge->discovery) : 0; }

ib_err_t ib_bridge_step(ib_bridge_t* bridge, int timeout_ms) {
    struct pollfd sockets[IB_BRIDGE_CONNECTIONS_MAX + 2];
    int64_t now = now_ms();

    connect_to_peers(bridge, now);
    if (bridge->discovery) ib_bridge_discovery_announce(bridge->discovery, now);

    size_t served = bridge->connection_count;
    for (size_t i = 0; i < served; i++) {
        const ib_bridge_connection_t* connection = bridge->connections[i];
        bool sends = connection->state == IB_BRIDGE_CONNECTING || connection->out.size > 0;

        sockets[i] = (struct pollfd){.fd = connection->descriptor, .events = POLLIN};
        if (connection->state == IB_BRIDGE_CONNECTING) sockets[i].events = 0;
        if (sends) sockets[i].events |= POLLOUT;
    }
    if (now >= bridge->listen_again_at) bridge->listen_again_at = 0;
    sockets[served] = (struct pollfd){.fd = bridge->listen_again_at == 0 ? bridge->listener : -1, .events = POLLIN};
    sockets[served + 1] = (struct pollfd){.fd = bridge->discovery ? ib_bridge_discovery_socket(bridge->discovery) : -1, .events = POLLIN};

    /* A wait ended by a signal is a round with nothing received. */
    int ready = poll(sockets, (nfds_t)(served + 2), wait_of(bridge, timeout_ms, now));
    if (ready < 0 && errno != EINTR) return ib_error_refuse(IB_ERR_NO_MEMORY, "The sockets can't be waited for: %s", strerror(errno));
    now = now_ms();

    for (size_t i = 0; ready > 0 && i < served; i++) {
        if (sockets[i].revents) serve(bridge, bridge->connections[i], sockets[i].revents, now);
    }
    if (ready > 0 && sockets[served].revents) accept_connections(bridge, now);
    if (ready > 0 && sockets[served + 1].revents) hear_bridges(bridge, now); /* last: who is linked by now is not connected to */

    for (size_t i = 0; i < bridge->connection_count; i++) {
        ib_bridge_connection_t* connection = bridge->connections[i];

        if (connection->state == IB_BRIDGE_READY || now < connection->deadline || connection->is_broken) continue;
        if (connection->state == IB_BRIDGE_GREETING) {
            ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "no greeting in time");
            ib_bridge_connection_refuse(connection);
        } else if (connection->state == IB_BRIDGE_PROVING) {
            ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "no proof of the key in time");
            ib_bridge_connection_refuse(connection);
        }
        ib_bridge_connection_fail(connection, "no answer in time");
    }
    forget_broken(bridge, now);

    ib_err_t err = IB_OK;
    if (now >= bridge->next_requests) {
        err = read_requests(bridge);
        bridge->next_requests = now + IB_BRIDGE_REQUESTS_PERIOD_MS;
    }
    ping_peers(bridge, now);

    bool is_topics_round = now >= bridge->next_topics;
    if (is_topics_round) {
        ib_bridge_imports_round(bridge->imports, now);
        ib_bridge_exports_round(bridge->exports);
        bridge->next_topics = now + IB_BRIDGE_TOPICS_PERIOD_MS;
    }
    forget_broken(bridge, now);
    if (is_topics_round) publish_measures(bridge);

    return err;
}
