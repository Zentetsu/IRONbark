/*
 * test_link.c — a bridge linked to another one: the greeting, the topics asked and sent, both ways, and the faults.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 to §8.
 * Plan: docs/TEST_PLAN.md §11, LNK-01 to LNK-62.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Two bridges can't run on one machine: one request list per machine, and a copy has the name of its topic. So one
 * bridge runs here, by calls of ib_bridge_step, and the test is the other one: it speaks the protocol on sockets of
 * 127.0.0.1. One thread: every wait is a loop of steps with a limit of time. The bridge hosts the request list: this
 * program never runs beside another that does (RESOURCE_LOCK in CMake). Each test has topic names of its own.
 *
 * The discovery is off but in its own tests. There the bridge has any free UDP port, and announces itself to the UDP
 * socket of the test, on 127.0.0.1: nothing is broadcast, nothing leaves the machine.
 *
 * Neither side has a key but in the tests of the key.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "link/link.h"
#include "proof/proof.h"
#include "requests/requests.h"
#include "source/source.h"
#include "status/status.h"
#include "unity.h"
#include "wire/wire.h"

/** The longest wait for something that must come. */
#define WAIT_MS 10000
/** How long nothing must come: several times each period of the bridge. */
#define QUIET_MS 250

/** How often the bridge announces itself in the tests of the discovery. */
#define ANNOUNCE_MS 50

#define PEERS 4
/** The first messages of the bridge that a peer keeps as they came, and the room for each. */
#define LOG_COUNT 32
#define LOG_SIZE 512
#define NO_VALUE INT64_MIN

/** The fields of most topics here. In a block: i is the bit 0, n the bit 1, img the bit 2, late the bit 3. */
#define FIELDS                                                                             \
    "{ \"name\": \"i\", \"type\": \"int\", \"width\": 64, \"default\": 5 },"               \
    "{ \"name\": \"n\", \"type\": \"int\", \"width\": 64, \"default\": 6 },"               \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [2, 2], \"dtype\": \"uint8\" }," \
    "{ \"name\": \"late\", \"type\": \"int\", \"width\": 64 }"
/** The same as a peer gives them: a definition has no default. */
#define SENT_FIELDS                                                                        \
    "{ \"name\": \"i\", \"type\": \"int\", \"width\": 64 },"                               \
    "{ \"name\": \"n\", \"type\": \"int\", \"width\": 64 },"                               \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [2, 2], \"dtype\": \"uint8\" }," \
    "{ \"name\": \"late\", \"type\": \"int\", \"width\": 64 }"
#define OTHER_FIELDS "{ \"name\": \"other\", \"type\": \"int\", \"width\": 64, \"default\": 9 }"

static const sm_numpy_desc_t IMG = {.dtype = SM_DTYPE_UINT8, .ndim = 2, .shape = {2, 2}};

/** The test as another bridge: one end of a connection. */
typedef struct {
    int socket;     /* -1: none */
    bool is_paused; /* it reads nothing */
    bool has_ended; /* the bridge closed the connection */
    uint8_t* bytes; /* received, not taken yet */
    size_t size;
    size_t room;
    size_t total; /* received since the start */

    /* The bridge pings a peer all the time: its PINGs are counted here, and are no message for the tests. */
    size_t pings;
    uint64_t last_ping; /* the number of the last one */
    bool answers;       /* each one is answered when it is met */

    /* The two HELLOs, for the proofs. */
    uint64_t id; /* given to the bridge */
    uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE];
    uint64_t bridge_id; /* received from it */
    uint8_t bridge_challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE];

    /* The signatures, when the two have a key. Each message of the bridge is checked when it is met. */
    bool signs;                  /* the test gave its proof: what it sends is signed */
    bool checks;                 /* the bridge gave its own: what it sends is signed */
    ib_bridge_signer_t sent;     /* of the test */
    ib_bridge_signer_t received; /* of the bridge */
    struct {
        uint8_t bytes[LOG_SIZE]; /* with the signature */
        size_t size;             /* 0: it was larger */
    } log[LOG_COUNT];            /* the signed messages of the bridge, by their number */
} peer_t;

static ib_bridge_t* bridge = NULL;
static const char* bridge_key = NULL; /* the key the next bridge starts with; NULL: none */
static const char* test_key = NULL;   /* the key of the peers of the test */
static peer_t peers[PEERS];
static int listener = -1;
static uint16_t listener_port = 0;
static int announcer = -1; /* the UDP socket of the test */
static char found_at[64];  /* the address of the last bridge found */
static ib_node_t* host_node = NULL;
static ib_node_t* guest_node = NULL;
static ib_topic_t* host = NULL;
static ib_topic_t* guest = NULL;

static char folder[PATH_MAX];
static char topic[32];
static char events[65536]; /* one line per event, as the program prints them */
static int test_number = 0;

static ib_bridge_message_t message; /* the last one received; its body is a copy */
static uint8_t* message_body = NULL;

/* ---- Helpers: time and events ---- */

static void quiet(sm_err_t code, const char* text, void* user_data) {
    (void)code;
    (void)text;
    (void)user_data;
}

static int64_t now_ms(void) {
    struct timespec now = {0};

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void on_event(const ib_bridge_event_t* event, void* user_data) {
    static const char* const names[] = {"listening",      "connected",      "disconnected", "refused",       "wanted",     "unwanted",  "copy started",     "copy stopped",
                                        "export started", "export stopped", "conflict",     "topic refused", "round trip", "discovery", "discovery failed", "found"};
    size_t length = strlen(events);

    TEST_ASSERT_EQUAL_PTR(events, user_data);
    snprintf(events + length, sizeof(events) - length, "%s:%s%s%s%s\n", names[event->kind], event->topic ? " " : "", event->topic ? event->topic : "", event->why ? " " : "",
             event->why ? event->why : "");
    if (event->kind == IB_BRIDGE_EVENT_FOUND) snprintf(found_at, sizeof(found_at), "%s", event->peer);
}

static size_t count_events(const char* text) {
    size_t count = 0;

    for (const char* at = strstr(events, text); at; at = strstr(at + 1, text)) count++;
    return count;
}

/* ---- Helpers: the bridge, one round at a time ---- */

/* Receive what came for each peer that reads. */
static void receive_all(void) {
    for (int i = 0; i < PEERS; i++) {
        peer_t* peer = &peers[i];

        while (peer->socket >= 0 && !peer->is_paused && !peer->has_ended) {
            if (peer->room - peer->size < 65536) {
                peer->room = peer->room * 2 + 65536;
                peer->bytes = realloc(peer->bytes, peer->room);
                TEST_ASSERT_NOT_NULL(peer->bytes);
            }
            ssize_t count = recv(peer->socket, peer->bytes + peer->size, peer->room - peer->size, 0);
            if (count > 0) {
                peer->size += (size_t)count;
                peer->total += (size_t)count;
            } else if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                peer->has_ended = true;
            } else {
                break;
            }
        }
    }
}

static void step(void) {
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_step(bridge, 2), ib_last_error_message());
    receive_all();
}

static void step_for(int64_t duration) {
    for (int64_t end = now_ms() + duration; now_ms() < end;) step();
}

static void wait_event(const char* text, size_t count, int line) {
    for (int64_t end = now_ms() + WAIT_MS; count_events(text) < count && now_ms() < end;) step();
    if (count_events(text) != count) {
        static char report[sizeof(events) + 128];
        snprintf(report, sizeof(report), "expected %zu times '%s' in:\n%s", count, text, events);
        UNITY_TEST_FAIL(line, report);
    }
}
#define WAIT_EVENT(text, count) wait_event((text), (count), __LINE__)

/* Give the bridge its key, if it has one. */
static void set_key(ib_bridge_options_t* options) {
    options->key = (const uint8_t*)bridge_key;
    options->key_size = bridge_key ? strlen(bridge_key) : 0;
}

static ib_err_t start_with(const char* const* list, size_t count, uint16_t port) {
    ib_bridge_options_t options = {.group = "robot", .port = port, .peers = list, .peer_count = count, .discovery = false, .on_event = on_event, .user_data = events};

    set_key(&options);
    return ib_bridge_start(&options, &bridge);
}

static void start_bridge(void) { TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, start_with(NULL, 0, 0), ib_last_error_message()); }

/* ---- Helpers: the test as another bridge ---- */

static peer_t* add_peer(int descriptor) {
    for (int i = 0; i < PEERS; i++) {
        if (peers[i].socket >= 0) continue;

        TEST_ASSERT_NOT_EQUAL(-1, fcntl(descriptor, F_SETFL, O_NONBLOCK));
#ifdef SO_NOSIGPIPE
        int on = 1;
        setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        free(peers[i].bytes);
        peers[i] = (peer_t){.socket = descriptor};
        return &peers[i];
    }
    TEST_FAIL_MESSAGE("no peer left");
    return NULL;
}

static void close_peer(peer_t* peer) {
    close(peer->socket);
    peer->socket = -1;
}

/* Connect to the bridge; nothing is said yet. */
static peer_t* connect_peer(void) {
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(ib_bridge_port(bridge))};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_NOT_EQUAL(-1, descriptor);
    TEST_ASSERT_EQUAL(0, connect(descriptor, (const struct sockaddr*)&address, sizeof(address)));
    return add_peer(descriptor);
}

/* Listen as a bridge that the one under test connects to; gives the port. */
static uint16_t listen_as_peer(uint16_t port) {
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
    socklen_t size = sizeof(address);
    int on = 1;

    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_NOT_EQUAL(-1, listener);
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    TEST_ASSERT_EQUAL(0, bind(listener, (const struct sockaddr*)&address, sizeof(address)));
    TEST_ASSERT_EQUAL(0, listen(listener, 4));
    TEST_ASSERT_EQUAL(0, getsockname(listener, (struct sockaddr*)&address, &size));
    TEST_ASSERT_NOT_EQUAL(-1, fcntl(listener, F_SETFL, O_NONBLOCK));
    listener_port = ntohs(address.sin_port);
    return listener_port;
}

/* The connection that the bridge makes to the listener. */
static peer_t* accept_peer(void) {
    for (int64_t end = now_ms() + WAIT_MS; now_ms() < end;) {
        int descriptor = accept(listener, NULL, NULL);
        if (descriptor >= 0) return add_peer(descriptor);
        step();
    }
    TEST_FAIL_MESSAGE("the bridge did not connect");
    return NULL;
}

/* A bridge that connects to the listener of the test. */
static void start_with_listener(void) {
    char text[32];
    const char* const list[] = {text};

    snprintf(text, sizeof(text), "127.0.0.1:%u", (unsigned)listen_as_peer(0));
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, start_with(list, 1, 0), ib_last_error_message());
}

static void send_bytes(peer_t* peer, const void* bytes, size_t size) {
    const uint8_t* at = bytes;
    int flags = 0;
#ifdef __linux__
    flags = MSG_NOSIGNAL;
#endif

    for (int64_t end = now_ms() + WAIT_MS; size > 0;) {
        TEST_ASSERT_TRUE_MESSAGE(now_ms() < end, "the bridge does not read");
        ssize_t count = send(peer->socket, at, size, flags);
        if (count > 0) {
            at += count;
            size -= (size_t)count;
        } else {
            TEST_ASSERT_TRUE_MESSAGE(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR), "the connection is lost");
            step();
        }
    }
}

/* Send a message, signed when it has to be. */
static void send_parts(peer_t* peer, const void* head, size_t head_size, const void* body, size_t size) {
    uint8_t signature[IB_BRIDGE_DIGEST_SIZE];

    if (peer->signs) ib_bridge_sign(&peer->sent, head, head_size, body, size, signature);
    send_bytes(peer, head, head_size);
    send_bytes(peer, body, size);
    if (peer->signs) send_bytes(peer, signature, sizeof(signature));
}

static void send_message(peer_t* peer, ib_bridge_message_type_t type, const char* name, const void* body, size_t size) {
    uint8_t head[IB_BRIDGE_WIRE_HEAD_MAX];

    send_parts(peer, head, ib_bridge_wire_head(head, type, name, size), body, size);
}

/* A HELLO with a challenge; NULL: without a key. */
static void send_hello_with(peer_t* peer, uint64_t id, const uint8_t* challenge) {
    uint8_t hello[IB_BRIDGE_WIRE_HELLO_MAX];

    peer->id = id;
    if (challenge) memcpy(peer->challenge, challenge, sizeof(peer->challenge));
    send_bytes(peer, hello, ib_bridge_wire_hello(hello, id, challenge, "robot"));
}

static void send_hello(peer_t* peer, uint64_t id) {
    static uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE]; /* another one each time */

    challenge[0]++;
    send_hello_with(peer, id, test_key ? challenge : NULL);
}

/* The proof of the test, made with a key, once the two HELLOs are known. */
static void make_proof(const peer_t* peer, const char* key, uint8_t proof[IB_BRIDGE_DIGEST_SIZE]) {
    const ib_bridge_side_t ourself = {.id = peer->id, .challenge = peer->challenge};
    const ib_bridge_side_t other = {.id = peer->bridge_id, .challenge = peer->bridge_challenge};

    ib_bridge_proof((const uint8_t*)key, strlen(key), &ourself, &other, "robot", proof);
}

static void send_proof(peer_t* peer, const uint8_t proof[IB_BRIDGE_DIGEST_SIZE]) {
    uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE];

    send_parts(peer, bytes, ib_bridge_wire_proof(bytes, proof), NULL, 0);
}

/* Make what signs the messages of the two directions, with a key. */
static void make_signers(const peer_t* peer, const char* key, ib_bridge_signer_t* sent, ib_bridge_signer_t* received) {
    const ib_bridge_side_t ourself = {.id = peer->id, .challenge = peer->challenge};
    const ib_bridge_side_t other = {.id = peer->bridge_id, .challenge = peer->bridge_challenge};

    ib_bridge_signers((const uint8_t*)key, strlen(key), &ourself, &other, "robot", sent, received);
}

/* Prove that the test has its key. */
static void prove(peer_t* peer) {
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];

    make_proof(peer, test_key, proof);
    send_proof(peer, proof);
    peer->signs = true;
}

static void send_number(peer_t* peer, ib_bridge_message_type_t type, uint64_t number) {
    uint8_t bytes[IB_BRIDGE_WIRE_NUMBER_SIZE];

    send_parts(peer, bytes, ib_bridge_wire_number(bytes, type, number), NULL, 0);
}

/* Check the signature of the next message a peer received, and keep the message; false when it is not whole. */
static bool check_signature(peer_t* peer) {
    size_t whole = 0;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_wire_measure(peer->bytes, peer->size, &whole), ib_last_error_message());
    if (whole == 0 || peer->size < whole + IB_BRIDGE_DIGEST_SIZE) return false;

    uint64_t number = peer->received.count;
    TEST_ASSERT_TRUE_MESSAGE(ib_bridge_signature_is_right(&peer->received, peer->bytes, whole, peer->bytes + whole), "the signature of the bridge is wrong");
    whole += IB_BRIDGE_DIGEST_SIZE;
    if (number < LOG_COUNT && whole <= LOG_SIZE) {
        memcpy(peer->log[number].bytes, peer->bytes, whole);
        peer->log[number].size = whole;
    }
    return true;
}

/* Take the next message a peer received, if it is there: a PING too. */
static bool take_any(peer_t* peer) {
    size_t used = 0;

    if (peer->checks && !check_signature(peer)) return false;
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_wire_decode(peer->bytes, peer->size, &message, &used), ib_last_error_message());
    if (used == 0) return false;
    if (peer->checks) used += IB_BRIDGE_DIGEST_SIZE;

    if (message.type == IB_BRIDGE_HELLO) {
        peer->bridge_id = message.id;
        memcpy(peer->bridge_challenge, message.challenge, sizeof(peer->bridge_challenge));
    }

    if (message.type == IB_BRIDGE_PROOF && test_key) {
        make_signers(peer, test_key, &peer->sent, &peer->received);
        peer->checks = true;
    }

    free(message_body);
    message_body = malloc(message.body_size + 1);
    TEST_ASSERT_NOT_NULL(message_body);
    if (message.body_size) memcpy(message_body, message.body, message.body_size);
    message_body[message.body_size] = '\0';
    message.body = message_body;

    peer->size -= used;
    memmove(peer->bytes, peer->bytes + used, peer->size);
    return true;
}

/* Take the next message a peer received, if it is there. The PINGs are taken on the way. */
static bool take_message(peer_t* peer) {
    while (take_any(peer)) {
        if (message.type != IB_BRIDGE_PING) return true;

        peer->pings++;
        peer->last_ping = message.number;
        if (peer->answers) send_number(peer, IB_BRIDGE_PONG, message.number);
    }
    return false;
}

/* The next message of the bridge to this peer is of this type and about this name. */
static void expect(peer_t* peer, ib_bridge_message_type_t type, const char* name, int line) {
    bool found = false;

    for (int64_t end = now_ms() + WAIT_MS; !found && now_ms() < end;) {
        step();
        found = take_message(peer);
        if (!found && peer->has_ended) break;
    }
    UNITY_TEST_ASSERT(found, line, "no message came");
    UNITY_TEST_ASSERT_EQUAL_INT(type, message.type, line, "the type of the message");
    UNITY_TEST_ASSERT_EQUAL_STRING(name, message.name, line, NULL);
}
#define EXPECT(peer, type, name) expect((peer), (type), (name), __LINE__)

/* Nothing comes to this peer, which stays connected. */
static void expect_nothing(peer_t* peer, int line) {
    step_for(QUIET_MS);
    UNITY_TEST_ASSERT(!peer->has_ended, line, "the connection was closed");
    UNITY_TEST_ASSERT(!take_message(peer), line, "a message came");
    UNITY_TEST_ASSERT_EQUAL_INT(0, peer->size, line, "something came");
}
#define EXPECT_NOTHING(peer) expect_nothing((peer), __LINE__)

/* The bridge closes the connection. */
static void expect_closed(peer_t* peer, int line) {
    for (int64_t end = now_ms() + WAIT_MS; !peer->has_ended && now_ms() < end;) step();
    UNITY_TEST_ASSERT(peer->has_ended, line, "the connection is still there");
    close_peer(peer);
}
#define EXPECT_CLOSED(peer) expect_closed((peer), __LINE__)

/* The bridge closes the connection, and sends nothing before: not even a PING. */
static void expect_closed_at_once(peer_t* peer, int line) {
    for (int64_t end = now_ms() + WAIT_MS; !peer->has_ended && now_ms() < end;) step();
    UNITY_TEST_ASSERT(peer->has_ended, line, "the connection is still there");
    UNITY_TEST_ASSERT_EQUAL_INT(0, peer->size, line, "something came before the end");
    close_peer(peer);
}
#define EXPECT_CLOSED_AT_ONCE(peer) expect_closed_at_once((peer), __LINE__)

/* A peer whose greeting is done. */
static peer_t* linked_peer(uint64_t id) {
    size_t before = count_events("\nconnected:");
    peer_t* peer = connect_peer();

    send_hello(peer, id);
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    if (test_key) {
        EXPECT(peer, IB_BRIDGE_PROOF, "");
        prove(peer);
    }
    WAIT_EVENT("\nconnected:", before + 1);
    return peer;
}

/* ---- Helpers: blocks of values, written and read byte by byte ---- */

/* A block of the fields of FIELDS: ints that are NO_VALUE, and an img that is NULL, have none. */
static size_t make_block(uint8_t* block, int64_t i, int64_t n, const uint8_t* img, int64_t late) {
    const int64_t ints[4] = {i, n, 0, late};
    size_t at = 4;

    memset(block, 0, 128);
    block[0] = 4;
    for (int field = 0; field < 4; field++) {
        const void* value = field == 2 ? (const void*)img : &ints[field];
        uint8_t size = field == 2 ? 4 : 8;
        bool has_value = field == 2 ? img != NULL : ints[field] != NO_VALUE;

        block[at] = has_value;
        block[at + 1] = has_value ? size : 0;
        at += 5;
        if (has_value) {
            memcpy(block + at, value, size);
            at += size;
        }
    }
    return at;
}

/* The next message of the bridge is this block, and nothing else. */
static void expect_values(peer_t* peer, int64_t i, int64_t n, const uint8_t* img, int64_t late, int line) {
    uint8_t block[128];
    size_t size = make_block(block, i, n, img, late);

    expect(peer, IB_BRIDGE_VALUES, topic, line);
    UNITY_TEST_ASSERT_EQUAL_INT(size, message.body_size, line, "the size of the block");
    UNITY_TEST_ASSERT_EQUAL_HEX8_ARRAY(block, message.body, size, line, "the block");
}
#define EXPECT_VALUES(peer, i, n, img, late) expect_values((peer), (i), (n), (img), (late), __LINE__)

static void send_values(peer_t* peer, int64_t i, int64_t n, const uint8_t* img, int64_t late) {
    uint8_t block[128];
    size_t size = make_block(block, i, n, img, late);

    send_message(peer, IB_BRIDGE_VALUES, topic, block, size);
}

static void send_definition(peer_t* peer, const char* name_in_text, const char* fields) {
    char text[1024];
    int length = snprintf(text, sizeof(text), "{ \"version\": 2, \"name\": \"%s\", \"fields\": [%s] }", name_in_text, fields);

    send_message(peer, IB_BRIDGE_DEFINITION, topic, text, (size_t)length);
}

/* ---- Helpers: the nodes of this machine ---- */

static void start_host(const char* fields) {
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/topic.json", folder);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL(file);
    fprintf(file, "{ \"version\": 2, \"name\": \"%s\", \"fields\": [%s] }", topic, fields);
    fclose(file);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("host", &host_node));
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_host(host_node, topic, path), ib_last_error_message());
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(host_node, topic, &host));
}

static void stop_host(void) {
    ib_node_close(host_node);
    host_node = NULL;
    host = NULL;
}

static void start_guest(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &guest_node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(guest_node, topic));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(guest_node, topic, &guest));
}

static void stop_guest(void) {
    ib_node_close(guest_node);
    guest_node = NULL;
    guest = NULL;
}

static bool is_available(void) {
    bool available = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(guest, &available));
    return available;
}

/* Read an int; NO_VALUE when it is none, or when the host is not there. */
static int64_t read_int(ib_topic_t* of, const char* field) {
    int64_t value = 0;
    bool is_none = false;

    return ib_read_int(of, field, &value, &is_none) == IB_OK && !is_none ? value : NO_VALUE;
}

/* A value arrives in a topic. */
static void wait_int(ib_topic_t* of, const char* field, int64_t expected, int line) {
    for (int64_t end = now_ms() + WAIT_MS; read_int(of, field) != expected && now_ms() < end;) step();
    UNITY_TEST_ASSERT_EQUAL_INT64(expected, read_int(of, field), line, field);
}
#define WAIT_INT(of, field, expected) wait_int((of), (field), (expected), __LINE__)

/* The side of a guest, up to its copy: a node that wants the topic, and a peer that has it. */
static peer_t* start_copy(uint64_t id) {
    start_bridge();
    start_guest();
    peer_t* peer = linked_peer(id);
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    send_definition(peer, topic, SENT_FIELDS);
    WAIT_EVENT("copy started:", 1);
    return peer;
}

/* The side of a host: a topic, and a peer that received its first values. */
static peer_t* start_export(uint64_t id) {
    const uint8_t zeros[4] = {0};

    start_bridge();
    start_host(FIELDS);
    peer_t* peer = linked_peer(id);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT_VALUES(peer, 5, 6, zeros, NO_VALUE);
    return peer;
}

void setUp(void) {
    test_number++;
    snprintf(topic, sizeof(topic), "lk%ld_%d", (long)getpid() % 100000, test_number);
    snprintf(folder, sizeof(folder), "/tmp/ib_link_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
    setenv("TMPDIR", folder, 1);
    events[0] = '\0';
    for (int i = 0; i < PEERS; i++) peers[i] = (peer_t){.socket = -1};
}

void tearDown(void) {
    char command[PATH_MAX + 16];

    if (bridge_key) TEST_ASSERT_NULL_MESSAGE(strstr(events, bridge_key), "an event gives the key");
    bridge_key = NULL;
    test_key = NULL;

    stop_guest();
    stop_host();
    ib_bridge_stop(bridge);
    bridge = NULL;

    for (int i = 0; i < PEERS; i++) {
        if (peers[i].socket >= 0) close(peers[i].socket);
        free(peers[i].bytes);
    }
    if (listener >= 0) close(listener);
    listener = -1;
    if (announcer >= 0) close(announcer);
    announcer = -1;
    free(message_body);
    message_body = NULL;

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL(0, system(command));
}

/* ---- Tests: the start and the greeting ---- */

/* LNK-01: a bridge greets a peer that connects, and one that it connects to; they are connected once both greeted. */
static void test_greeting(void) {
    start_with_listener();
    TEST_ASSERT_NOT_EQUAL(0, ib_bridge_port(bridge));
    TEST_ASSERT_EQUAL_size_t(1, count_events("listening:"));

    peer_t* of_bridge = accept_peer();
    EXPECT(of_bridge, IB_BRIDGE_HELLO, "robot");
    uint64_t id = message.id;
    TEST_ASSERT_TRUE(id != 0);
    TEST_ASSERT_EQUAL_size_t(0, count_events("\nconnected:"));
    send_hello(of_bridge, 1000);
    WAIT_EVENT("\nconnected:", 1);

    peer_t* of_test = connect_peer();
    EXPECT(of_test, IB_BRIDGE_HELLO, "robot");
    TEST_ASSERT_TRUE(id == message.id);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));
    send_hello(of_test, 1001);
    WAIT_EVENT("\nconnected:", 2);

    close_peer(of_test);
    WAIT_EVENT("disconnected:", 1);
    EXPECT_NOTHING(of_bridge);
}

/* LNK-02: a wrong start: a wrong group, a wrong peer, a port that is taken. Nothing is left: the next one starts. */
static void test_wrong_start(void) {
    const char* const wrong[] = {"", ":1", "a b", "host:", "host:0", "host:65536", "host:99999999999999999999", "host:1x", "host:1:2", "host:-1"};
    ib_bridge_options_t options = {.group = "not a name"};

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_bridge_start(&options, &bridge));
    options.group = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_bridge_start(&options, &bridge));

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_INVALID_ARGUMENT, start_with(&wrong[i], 1, 0), wrong[i]);

    uint16_t port = listen_as_peer(0);
    /* The socket of the test has the port for 127.0.0.1 only: the bridge asks for every network. */
    close(listener);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_EQUAL(0, bind(listener, (const struct sockaddr*)&address, sizeof(address)));
    TEST_ASSERT_EQUAL(0, listen(listener, 1));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, start_with(NULL, 0, port));
    TEST_ASSERT_NULL(bridge);

    const char* const good[] = {"127.0.0.1:65535", "10.255.255.1"};
    TEST_ASSERT_EQUAL_HEX(IB_OK, start_with(good, 2, 0));
}

/* LNK-03: a wrong greeting closes the connection and says why: another magic, another version, another group, another
 * message, no id. The bridge goes on. */
static void test_wrong_greetings(void) {
    uint8_t hello[IB_BRIDGE_WIRE_HELLO_MAX];
    const struct {
        size_t at; /* the byte changed */
        uint8_t value;
        const char* why;
    } wrong[] = {{5, 'X', "refused: not a bridge"}, {9, 2, "refused: version 2"}, {52, 'x', "refused: it is of the group 'xobot'"}, {10, 0, "refused: a greeting without the id"}};

    start_bridge();

    for (size_t i = 0; i < 4; i++) {
        peer_t* peer = connect_peer();
        size_t size = ib_bridge_wire_hello(hello, 5, NULL, "robot");
        hello[wrong[i].at] = wrong[i].value;
        send_bytes(peer, hello, size);
        EXPECT_CLOSED(peer);
        WAIT_EVENT(wrong[i].why, 1);
    }

    peer_t* rude = connect_peer();
    send_message(rude, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT_CLOSED(rude);
    WAIT_EVENT("refused: no greeting", 1);

    /* The same reason from the same machine is not told again. */
    rude = connect_peer();
    send_message(rude, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT_CLOSED(rude);
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused: no greeting"));

    TEST_ASSERT_EQUAL_size_t(0, count_events("\nconnected:"));
    linked_peer(1000);
}

/* LNK-04: the two bridges each connected to the other: the connection that the smaller id started is the one that stays,
 * whichever id is the smaller and whichever connection was ready first. What was asked is asked on the one that stays.
 * While the other bridge is linked, the bridge does not connect to it again; then it does. */
static void test_two_connections(void) {
    for (int turn = 0; turn < 4; turn++) {
        bool test_is_smaller = turn % 2;
        bool theirs_first = turn / 2; /* the connection that the test starts is ready first */
        events[0] = '\0';

        start_with_listener();
        start_guest();
        peer_t* of_bridge = accept_peer();
        EXPECT(of_bridge, IB_BRIDGE_HELLO, "robot");
        uint64_t id = test_is_smaller ? message.id - 1 : message.id + 1;
        TEST_ASSERT_TRUE(id != 0); /* wrong once in 2^63 */

        peer_t* of_test = connect_peer();
        EXPECT(of_test, IB_BRIDGE_HELLO, "robot");

        peer_t* first = theirs_first ? of_test : of_bridge;
        peer_t* second = theirs_first ? of_bridge : of_test;
        peer_t* kept = test_is_smaller ? of_test : of_bridge;
        peer_t* closed = test_is_smaller ? of_bridge : of_test;

        send_hello(first, id);
        EXPECT(first, IB_BRIDGE_WANT, topic);
        send_hello(second, id);
        EXPECT_CLOSED(closed);
        if (kept == second) EXPECT(kept, IB_BRIDGE_WANT, topic);
        EXPECT_NOTHING(kept);

        if (test_is_smaller) {
            step_for(IB_BRIDGE_RETRY_MS + QUIET_MS);
            TEST_ASSERT_EQUAL_MESSAGE(-1, accept(listener, NULL, NULL), "connected again to a bridge that is linked");
            close_peer(kept);
            accept_peer();
        }

        stop_guest();
        ib_bridge_stop(bridge);
        bridge = NULL;
        for (int i = 0; i < PEERS; i++) {
            if (peers[i].socket >= 0) close_peer(&peers[i]);
        }
        close(listener);
        listener = -1;
    }
}

/* LNK-05: a second connection that the same side started is closed, and the first one goes on. A bridge that is given
 * its own address is told so once. */
static void test_twice_and_itself(void) {
    start_bridge();
    peer_t* first = linked_peer(1000);
    peer_t* second = connect_peer();
    send_hello(second, 1000);
    EXPECT_CLOSED(second);
    EXPECT_NOTHING(first);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));

    ib_bridge_stop(bridge);
    bridge = NULL;
    close_peer(first);
    events[0] = '\0';

    /* A port that was free just now. */
    char text[32];
    const char* const list[] = {text};
    uint16_t port = listen_as_peer(0);
    close(listener);
    listener = -1;
    snprintf(text, sizeof(text), "127.0.0.1:%u", (unsigned)port);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, start_with(list, 1, port), ib_last_error_message());
    WAIT_EVENT("refused: it is this bridge itself", 1);
    step_for(IB_BRIDGE_RETRY_MS + QUIET_MS);
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused:"));
}

/* LNK-06: a peer that is not there yet, then there, then lost, then back: the bridge connects again each time, and asks
 * again for what is wanted. */
static void test_reconnection(void) {
    start_with_listener();
    start_guest();

    struct sockaddr_in address = {0};
    socklen_t size = sizeof(address);
    TEST_ASSERT_EQUAL(0, getsockname(listener, (struct sockaddr*)&address, &size));
    close(listener); /* nobody there */
    listener = -1;
    step_for(QUIET_MS);
    TEST_ASSERT_EQUAL_size_t(0, count_events("refused:"));

    listen_as_peer(ntohs(address.sin_port));
    for (uint64_t turn = 1; turn <= 2; turn++) {
        peer_t* peer = accept_peer();
        send_hello(peer, turn); /* the bridge that comes back has another id */
        EXPECT(peer, IB_BRIDGE_HELLO, "robot");
        EXPECT(peer, IB_BRIDGE_WANT, topic);
        WAIT_EVENT("\nconnected:", turn);
        close_peer(peer);
        WAIT_EVENT("disconnected:", turn);
    }
}

/* LNK-07: what breaks the protocol closes the connection, and the others go on: random bytes before and after the
 * greeting, a second greeting, a length above the limit. */
static void test_garbage(void) {
    const uint8_t garbage[] = {0xde, 0xad, 0xbe, 0xef, 0, 1, 2, 3};
    const uint8_t endless[] = {IB_BRIDGE_VALUES, 0xff, 0xff, 0xff, 0xff};

    peer_t* good = start_export(1000);

    peer_t* peer = connect_peer();
    send_bytes(peer, garbage, sizeof(garbage));
    EXPECT_CLOSED(peer);

    peer = linked_peer(1001);
    send_bytes(peer, garbage, sizeof(garbage));
    EXPECT_CLOSED(peer);

    peer = linked_peer(1002);
    send_hello(peer, 1002);
    EXPECT_CLOSED(peer);

    peer = linked_peer(1003);
    send_bytes(peer, endless, sizeof(endless));
    EXPECT_CLOSED(peer);

    WAIT_EVENT("disconnected:", 3);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 50));
    EXPECT_VALUES(good, 50, NO_VALUE, NULL, NO_VALUE);
}

/* ---- Tests: the side of the guests ---- */

/* LNK-08: a topic that a node wants is asked once to each peer: those that are there, and one that comes later. */
static void test_want(void) {
    char second_topic[40];

    start_bridge();
    peer_t* first = linked_peer(1000);
    EXPECT_NOTHING(first);

    start_guest();
    EXPECT(first, IB_BRIDGE_WANT, topic);
    WAIT_EVENT("\nwanted:", 1);
    EXPECT_NOTHING(first);

    peer_t* second = linked_peer(1001);
    EXPECT(second, IB_BRIDGE_WANT, topic);

    snprintf(second_topic, sizeof(second_topic), "%sb", topic);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(guest_node, second_topic));
    EXPECT(first, IB_BRIDGE_WANT, second_topic);
    EXPECT(second, IB_BRIDGE_WANT, second_topic);
    EXPECT_NOTHING(first);
    EXPECT_NOTHING(second);
}

/* LNK-09: the definition makes the copy and the values arrive in it; a block with one field changes this field only.
 * Nothing is sent back: neither what was received, nor the zeros of the numpy array of a new copy. */
static void test_copy(void) {
    const uint8_t pixels[4] = {1, 2, 3, 4};
    uint8_t read_pixels[4] = {0};
    bool is_none = true;

    peer_t* peer = start_copy(1000);
    TEST_ASSERT_TRUE(is_available());
    EXPECT_NOTHING(peer);
    TEST_ASSERT_TRUE(read_int(guest, "i") == NO_VALUE);

    send_values(peer, 10, 20, pixels, NO_VALUE);
    WAIT_INT(guest, "i", 10);
    TEST_ASSERT_EQUAL_INT64(20, read_int(guest, "n"));
    TEST_ASSERT_TRUE(read_int(guest, "late") == NO_VALUE);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "img", &IMG, read_pixels, 4, &is_none));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(pixels, read_pixels, 4);

    send_values(peer, NO_VALUE, 21, NULL, NO_VALUE);
    WAIT_INT(guest, "n", 21);
    TEST_ASSERT_EQUAL_INT64(10, read_int(guest, "i"));
    EXPECT_NOTHING(peer);
}

/* LNK-10: what a guest writes on the copy goes to the peer, this field only, once. */
static void test_write_on_a_copy(void) {
    const uint8_t pixels[4] = {1, 2, 3, 4};

    peer_t* peer = start_copy(1000);
    send_values(peer, 10, 20, pixels, NO_VALUE);
    WAIT_INT(guest, "n", 20);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "n", 99));
    EXPECT_VALUES(peer, NO_VALUE, 99, NULL, NO_VALUE);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "late", 7));
    EXPECT_VALUES(peer, NO_VALUE, NO_VALUE, NULL, 7);
}

/* LNK-11: GONE: the guest sees that the host is not there. The next definition, with other fields, makes another copy,
 * without the topic being asked again. */
static void test_gone(void) {
    peer_t* peer = start_copy(1000);

    send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
    WAIT_EVENT("copy stopped:", 1);
    TEST_ASSERT_FALSE(is_available());
    EXPECT_NOTHING(peer);

    send_definition(peer, topic, OTHER_FIELDS);
    WAIT_EVENT("copy started:", 2);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "other", 3));
    EXPECT(peer, IB_BRIDGE_VALUES, topic);
}

/* LNK-62: a connection that the system gives up (here a reset; on a network, a machine that is cut) is not told as
 * closed by the peer. */
static void test_connection_given_up(void) {
    const struct linger now = {.l_onoff = 1, .l_linger = 0};

    peer_t* peer = start_copy(1000);

    /* Closed this way, the system sends a reset and not an end. */
    TEST_ASSERT_EQUAL(0, setsockopt(peer->socket, SOL_SOCKET, SO_LINGER, &now, sizeof(now)));
    close_peer(peer);
    WAIT_EVENT("disconnected: the connection is lost", 1);
    TEST_ASSERT_EQUAL_size_t(0, count_events("closed by the peer"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy stopped:"));
}

/* LNK-12: the peer is lost: its copies stop. It comes back: it is asked again. */
static void test_peer_lost(void) {
    peer_t* peer = start_copy(1000);

    close_peer(peer);
    WAIT_EVENT("disconnected: closed by the peer", 1);
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy stopped:"));
    TEST_ASSERT_FALSE(is_available());

    peer = linked_peer(1000);
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    send_definition(peer, topic, SENT_FIELDS);
    send_values(peer, 1, NO_VALUE, NULL, NO_VALUE);
    WAIT_INT(guest, "i", 1);
}

/* LNK-13: the last node that wants the topic closes: every peer that was asked gets a DROP and the copy stops. What the
 * peer sent before it knew is not an error, and makes no copy. Wanted again: asked again. */
static void test_no_longer_wanted(void) {
    peer_t* peer = start_copy(1000);
    peer_t* other = linked_peer(1001);
    EXPECT(other, IB_BRIDGE_WANT, topic);

    stop_guest();
    EXPECT(peer, IB_BRIDGE_DROP, topic);
    EXPECT(other, IB_BRIDGE_DROP, topic);
    WAIT_EVENT("unwanted:", 1);
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy stopped:"));

    send_values(peer, 1, 2, NULL, 3);
    send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
    send_definition(peer, topic, SENT_FIELDS);
    send_values(peer, 1, 2, NULL, 3);
    send_definition(other, topic, SENT_FIELDS);
    EXPECT_NOTHING(peer);
    EXPECT_NOTHING(other);
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy started:"));

    start_guest();
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    EXPECT(other, IB_BRIDGE_WANT, topic);
    send_definition(peer, topic, SENT_FIELDS);
    send_values(peer, 77, NO_VALUE, NULL, NO_VALUE);
    WAIT_INT(guest, "i", 77);
}

/* LNK-14: a definition or values that were never asked for, a definition that has another name inside, one that is no
 * JSON, and a wrong block: the connection is closed, no copy is made or left. */
static void test_not_asked_for(void) {
    uint8_t block[128];
    char asked[40];

    start_bridge();
    for (int turn = 0; turn < 3; turn++) {
        peer_t* peer = linked_peer(1000);
        if (turn == 0) send_definition(peer, topic, SENT_FIELDS);
        if (turn == 1) send_values(peer, 1, 2, NULL, 3);
        if (turn == 2) send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
        EXPECT_CLOSED(peer);
    }

    start_guest();
    snprintf(asked, sizeof(asked), "%sz", topic);
    for (int turn = 0; turn < 3; turn++) {
        peer_t* peer = linked_peer(1000);
        EXPECT(peer, IB_BRIDGE_WANT, topic);
        if (turn == 0) send_definition(peer, asked, SENT_FIELDS);
        if (turn == 1) send_message(peer, IB_BRIDGE_DEFINITION, topic, "{ \"name\"", 8);
        if (turn == 2) {
            send_definition(peer, topic, SENT_FIELDS);
            send_message(peer, IB_BRIDGE_VALUES, topic, block, make_block(block, 1, 2, NULL, 3) - 1);
        }
        EXPECT_CLOSED(peer);
    }
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy started:"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy stopped:"));
    TEST_ASSERT_FALSE(is_available());
}

/* LNK-15: a host of this machine has the topic: the peer gets a DROP and no copy is made. Its values, sent before it
 * knew, do not go into the topic of this machine, even when the peer asked for it. */
static void test_already_hosted(void) {
    start_bridge();
    start_guest();
    start_host(FIELDS);

    peer_t* peer = linked_peer(1000);
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_VALUES, topic);

    send_definition(peer, topic, SENT_FIELDS);
    send_values(peer, 1, 2, NULL, 3);
    EXPECT(peer, IB_BRIDGE_DROP, topic);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(0, count_events("copy started:"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("topic refused:"));
    TEST_ASSERT_EQUAL_INT64(5, read_int(host, "i"));
    TEST_ASSERT_EQUAL_INT64(5, read_int(guest, "i"));
}

/* LNK-16: a definition that SharedMemory refuses: a DROP, no copy, and the connection stays. */
static void test_refused_definition(void) {
    start_bridge();
    start_guest();
    peer_t* peer = linked_peer(1000);
    EXPECT(peer, IB_BRIDGE_WANT, topic);

    send_definition(peer, topic, "{ \"name\": \"x\", \"type\": \"unheard\" }");
    EXPECT(peer, IB_BRIDGE_DROP, topic);
    WAIT_EVENT("topic refused:", 1);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_FALSE(is_available());
}

/* LNK-17: two peers host the topic: a conflict. The copy stops and none is made, until the topic is no longer wanted. */
static void test_conflict(void) {
    peer_t* first = start_copy(1000);
    peer_t* second = linked_peer(1001);
    EXPECT(second, IB_BRIDGE_WANT, topic);

    send_definition(second, topic, SENT_FIELDS);
    WAIT_EVENT("conflict:", 1);
    EXPECT(first, IB_BRIDGE_DROP, topic);
    EXPECT(second, IB_BRIDGE_DROP, topic);
    TEST_ASSERT_FALSE(is_available());

    /* A third one is not asked; what the two still send makes no copy. */
    peer_t* third = linked_peer(1002);
    send_definition(first, topic, SENT_FIELDS);
    send_values(second, 1, 2, NULL, 3);
    EXPECT_NOTHING(third);
    EXPECT_NOTHING(first);
    TEST_ASSERT_EQUAL_size_t(1, count_events("copy started:"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("conflict:"));

    stop_guest();
    WAIT_EVENT("unwanted:", 1);
    start_guest();
    EXPECT(first, IB_BRIDGE_WANT, topic);
    EXPECT(second, IB_BRIDGE_WANT, topic);
    EXPECT(third, IB_BRIDGE_WANT, topic);
    send_definition(second, topic, SENT_FIELDS);
    WAIT_EVENT("copy started:", 2);
    TEST_ASSERT_TRUE(is_available());
}

/* ---- Tests: the side of the host ---- */

/* LNK-18: a topic of this machine that a peer wants: its definition, then every field that is not none, then only what
 * changes, and nothing while nothing does. */
static void test_export(void) {
    const uint8_t zeros[4] = {0};
    const uint8_t pixels[4] = {9, 8, 7, 6};

    start_bridge();
    start_host(FIELDS);
    peer_t* peer = linked_peer(1000);
    EXPECT_NOTHING(peer);

    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);

    ib_bridge_source_t* source = NULL;
    size_t length = 0;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_open(topic, &source));
    TEST_ASSERT_EQUAL_STRING(ib_bridge_source_definition(source, &length), (const char*)message.body);
    TEST_ASSERT_EQUAL_size_t(length, message.body_size);
    ib_bridge_source_close(source);

    EXPECT_VALUES(peer, 5, 6, zeros, NO_VALUE);
    WAIT_EVENT("export started:", 1);
    EXPECT_NOTHING(peer);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "n", 60));
    EXPECT_VALUES(peer, NO_VALUE, 60, NULL, NO_VALUE);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, pixels, 4));
    EXPECT_VALUES(peer, NO_VALUE, NO_VALUE, pixels, NO_VALUE);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "late", 1));
    EXPECT_VALUES(peer, NO_VALUE, NO_VALUE, NULL, 1);
    EXPECT_NOTHING(peer);

    /* Asked twice: answered once. */
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT_NOTHING(peer);
}

/* LNK-19: asked before its host is there, a topic is sent once it starts; the host stops: GONE; it comes back with other
 * fields: another definition and its values. */
static void test_host_comes_and_goes(void) {
    start_bridge();
    peer_t* peer = linked_peer(1000);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT_NOTHING(peer);

    start_host(FIELDS);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_VALUES, topic);

    stop_host();
    EXPECT(peer, IB_BRIDGE_GONE, topic);
    WAIT_EVENT("export stopped:", 1);
    send_values(peer, 1, 2, NULL, 3); /* sent before it knew */
    EXPECT_NOTHING(peer);

    start_host(OTHER_FIELDS);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    TEST_ASSERT_NOT_NULL(strstr((const char*)message.body, "other"));
    EXPECT(peer, IB_BRIDGE_VALUES, topic);
    TEST_ASSERT_EQUAL_size_t(4 + 5 + 8, message.body_size);
}

/* LNK-20: values from the peer go into the topic: the fields given only. What the topic then holds for these fields goes
 * back to the peer, once, and reaches another peer that has the topic. */
static void test_write_from_a_peer(void) {
    const uint8_t zeros[4] = {0};

    peer_t* peer = start_export(1000);
    peer_t* other = linked_peer(1001);
    send_message(other, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(other, IB_BRIDGE_DEFINITION, topic);
    EXPECT_VALUES(other, 5, 6, zeros, NO_VALUE);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 500));
    EXPECT_VALUES(peer, 500, NO_VALUE, NULL, NO_VALUE);
    EXPECT_VALUES(other, 500, NO_VALUE, NULL, NO_VALUE);

    send_values(peer, NO_VALUE, 66, NULL, NO_VALUE);
    WAIT_INT(host, "n", 66);
    TEST_ASSERT_EQUAL_INT64(500, read_int(host, "i"));
    EXPECT_VALUES(other, NO_VALUE, 66, NULL, NO_VALUE);
    EXPECT_VALUES(peer, NO_VALUE, 66, NULL, NO_VALUE);
    EXPECT_NOTHING(peer);
    EXPECT_NOTHING(other);
}

/* LNK-26: the host and a guest of the peer write the same field at the same moment: the two values cross. The last
 * values the peer receives for this field are those of the topic, so its copy ends equal to the topic. */
static void test_writes_that_cross(void) {
    peer_t* peer = start_export(1000);

    for (int round = 0; round < 6; round++) {
        int64_t last = NO_VALUE;

        /* Both before the bridge does anything: neither side has seen the write of the other. On odd rounds the bridge
         * is given time to send the host's value first. */
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "n", 700 + round));
        if (round % 2) step();
        send_values(peer, NO_VALUE, 800 + round, NULL, NO_VALUE);

        for (int64_t end = now_ms() + QUIET_MS * 2; now_ms() < end;) {
            step();
            while (take_message(peer)) {
                TEST_ASSERT_EQUAL_INT(IB_BRIDGE_VALUES, message.type);
                /* The field n is the second: after the count, and the state and the size of i, which has no value. */
                TEST_ASSERT_EQUAL_UINT8(0, message.body[4]);
                if (message.body[9]) memcpy(&last, message.body + 14, sizeof(last));
            }
        }

        TEST_ASSERT_NOT_EQUAL_MESSAGE(NO_VALUE, last, "the peer is told what the topic holds");
        TEST_ASSERT_EQUAL_INT64(read_int(host, "n"), last);
        TEST_ASSERT_EQUAL_INT64(800 + round, last);
    }
}

/* LNK-21: values that the topic can't take (of the fields of an older definition) are not an error of the peer: nothing
 * is written, and every value is sent again, so that its copy is right. */
static void test_refused_write(void) {
    const uint8_t zeros[4] = {0};
    const uint8_t other_block[] = {1, 0, 0, 0, 1, 8, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};

    peer_t* peer = start_export(1000);
    send_message(peer, IB_BRIDGE_VALUES, topic, other_block, sizeof(other_block));
    EXPECT_VALUES(peer, 5, 6, zeros, NO_VALUE);
    EXPECT_NOTHING(peer);
}

/* LNK-22: DROP: nothing more is sent. Wanted again: the definition and every value, again. */
static void test_drop(void) {
    peer_t* peer = start_export(1000);

    send_message(peer, IB_BRIDGE_DROP, topic, NULL, 0);
    WAIT_EVENT("export stopped:", 1);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 51));
    EXPECT_NOTHING(peer);

    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_VALUES, topic);

    close_peer(peer);
    WAIT_EVENT("export stopped:", 2);
}

/* LNK-23: a copy is never sent to another peer; once it is gone and a host of this machine has the topic, this one is. */
static void test_a_copy_is_not_exported(void) {
    peer_t* peer = start_copy(1000);
    peer_t* other = linked_peer(1001);
    EXPECT(other, IB_BRIDGE_WANT, topic);

    send_message(other, IB_BRIDGE_WANT, topic, NULL, 0);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    send_values(peer, 1, 2, NULL, 3);
    WAIT_INT(guest, "i", 1);
    EXPECT_NOTHING(other);
    EXPECT_NOTHING(peer);

    send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
    WAIT_EVENT("copy stopped:", 1);
    start_host(FIELDS);
    EXPECT(other, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);

    /* The peer that hosted it is a guest now: what it writes goes into the topic. */
    EXPECT(peer, IB_BRIDGE_VALUES, topic);
    send_values(peer, 123, NO_VALUE, NULL, NO_VALUE);
    WAIT_INT(host, "i", 123);
}

/* ---- Tests: the bytes on their way ---- */

/* LNK-24: a message that comes one byte at a time, and several that come at once, are read the same. */
static void test_cut_and_joined(void) {
    uint8_t bytes[256];
    uint8_t block[128];

    start_bridge();
    start_host(FIELDS);
    peer_t* peer = connect_peer();

    size_t size = ib_bridge_wire_hello(bytes, 1000, NULL, "robot");
    size += ib_bridge_wire_head(bytes + size, IB_BRIDGE_WANT, topic, 0);
    for (size_t i = 0; i < size; i++) {
        send_bytes(peer, bytes + i, 1);
        step();
    }
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_VALUES, topic);

    size = 0;
    for (int64_t i = 1; i <= 3; i++) {
        size_t block_size = make_block(block, i * 100, NO_VALUE, NULL, i);
        size_t head_size = ib_bridge_wire_head(bytes + size, IB_BRIDGE_VALUES, topic, block_size);
        TEST_ASSERT_TRUE(size + head_size + block_size <= sizeof(bytes));
        memcpy(bytes + size + head_size, block, block_size);
        size += head_size + block_size;
    }
    send_bytes(peer, bytes, size);
    WAIT_INT(host, "i", 300);
    TEST_ASSERT_EQUAL_INT64(3, read_int(host, "late"));
}

/* LNK-25: a peer that does not read: what waits for it stays small, whatever the host writes, another peer gets its
 * values, and the slow one gets the last ones when it reads again. */
static void test_slow_peer(void) {
    enum { SIDE = 1024, SIZE = SIDE * SIDE, WRITES = 100 };
    const sm_numpy_desc_t desc = {.dtype = SM_DTYPE_UINT8, .ndim = 2, .shape = {SIDE, SIDE}};

    uint8_t* image = calloc(1, SIZE);
    TEST_ASSERT_NOT_NULL(image);

    start_bridge();
    start_host("{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [1024, 1024], \"dtype\": \"uint8\" }, { \"name\": \"i\", \"type\": \"int\", \"width\": 64 }");
    peer_t* slow = linked_peer(1000);
    peer_t* fast = linked_peer(1001);
    send_message(slow, IB_BRIDGE_WANT, topic, NULL, 0);
    send_message(fast, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(slow, IB_BRIDGE_DEFINITION, topic);
    EXPECT(slow, IB_BRIDGE_VALUES, topic);
    EXPECT(fast, IB_BRIDGE_DEFINITION, topic);
    EXPECT(fast, IB_BRIDGE_VALUES, topic);

    size_t before = slow->total;
    slow->is_paused = true;
    for (int n = 1; n <= WRITES; n++) {
        memset(image, n, SIZE);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &desc, image, SIZE));
        EXPECT(fast, IB_BRIDGE_VALUES, topic);
        TEST_ASSERT_EQUAL_UINT8(n, message.body[message.body_size - 6]); /* before the state and the size of i */
    }

    slow->is_paused = false;
    int last = 0;
    int messages = 0;
    for (; last != WRITES; messages++) {
        EXPECT(slow, IB_BRIDGE_VALUES, topic);
        int n = message.body[message.body_size - 6];
        TEST_ASSERT_TRUE_MESSAGE(n > last, "the values come in order");
        last = n;
    }
    EXPECT_NOTHING(slow);
    free(image);

    /* What the system keeps in its own buffers is some MiB; the 100 images are 100. */
    TEST_ASSERT_TRUE_MESSAGE(slow->total - before < (size_t)50 * SIZE, "too much was kept for the slow peer");
    TEST_ASSERT_TRUE(messages < 50);
}

/* ---- Tests: the times measured ---- */

/* The next PING comes to this peer; gives its number. */
static uint64_t next_ping(peer_t* peer, int line) {
    size_t before = peer->pings;

    for (int64_t end = now_ms() + WAIT_MS; peer->pings == before && now_ms() < end;) {
        step();
        UNITY_TEST_ASSERT(!take_message(peer), line, "a message that is no ping");
    }
    UNITY_TEST_ASSERT(peer->pings > before, line, "no ping came");
    return peer->last_ping;
}
#define NEXT_PING(peer) next_ping((peer), __LINE__)

/* What a node is told. */
static double age_of(ib_topic_t* of) {
    double seconds = -1;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_age(of, &seconds));
    return seconds;
}

static double delay_of(ib_topic_t* of) {
    double seconds = -1;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_delay(of, &seconds));
    return seconds;
}

/* The number of the topic of the test in the status itself; NO_VALUE when it is not there. */
static int64_t status_of(const char* field) {
    static uint8_t bytes[IB_STATUS_DICT_SIZE];
    sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
    sm_t* status = NULL;
    size_t used = 0;
    bool is_none = false;
    bool done = false;
    bool is_it = false;
    uint32_t pairs = 0;
    int64_t number = NO_VALUE;
    sm_cursor_t cursor;
    sm_element_t element;

    options.wait_timeout_ms = 0;
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_open_name("ironbark_status", &options, &status));
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_read_dict(status, field, bytes, sizeof(bytes), &used, &is_none));
    sm_close(status);

    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_begin(&cursor, bytes, used, SM_TYPE_DICT, &pairs));
    for (;;) {
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_next(&cursor, &element, &done));
        if (done) return number;
        if (element.is_key)
            is_it = element.size == strlen(topic) && memcmp(element.bytes, topic, element.size) == 0;
        else if (is_it)
            number = element.value.i;
    }
}

/* LNK-27: a peer gets a PING at each period once it has greeted, and not before, each with another number, also while
 * nothing else is to be done. */
static void test_pings(void) {
    start_bridge();

    peer_t* peer = connect_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(0, peer->pings);

    send_hello(peer, 1000);
    uint64_t last = NEXT_PING(peer);
    int64_t start = now_ms();
    for (int i = 0; i < 10; i++) {
        uint64_t number = NEXT_PING(peer);
        TEST_ASSERT_TRUE(number > last);
        last = number;
    }

    /* Never faster than the period; how much slower depends on the machine. */
    int64_t duration = now_ms() - start;
    TEST_ASSERT_TRUE(duration >= 8 * IB_BRIDGE_PING_PERIOD_MS);
    TEST_ASSERT_TRUE(duration < 50 * IB_BRIDGE_PING_PERIOD_MS);
}

/* LNK-28: a PING is answered by a PONG with its number, whatever it is; each one, in order. Before the greeting it is
 * refused, as any message. */
static void test_pongs(void) {
    const uint64_t numbers[] = {0, 1, UINT64_MAX, 1};

    start_bridge();
    peer_t* peer = linked_peer(1000);
    for (size_t i = 0; i < 4; i++) {
        send_number(peer, IB_BRIDGE_PING, numbers[i]);
        EXPECT(peer, IB_BRIDGE_PONG, "");
        TEST_ASSERT_TRUE(message.number == numbers[i]);
    }
    EXPECT_NOTHING(peer);

    peer_t* rude = connect_peer();
    send_number(rude, IB_BRIDGE_PING, 1);
    EXPECT_CLOSED(rude);
}

/* LNK-29: the first round trip with a peer is told once. An answer to a ping that was not sent, or that is answered
 * already, closes the connection. */
static void test_wrong_answers(void) {
    start_bridge();

    for (int turn = 0; turn < 3; turn++) {
        peer_t* peer = linked_peer(1000);
        uint64_t number = NEXT_PING(peer);

        if (turn == 0) {
            send_number(peer, IB_BRIDGE_PONG, UINT64_MAX);
        } else if (turn == 1) {
            send_number(peer, IB_BRIDGE_PONG, 0);
        } else {
            send_number(peer, IB_BRIDGE_PONG, number);
            WAIT_EVENT("round trip:", 1);
            send_number(peer, IB_BRIDGE_PONG, NEXT_PING(peer));
            send_number(peer, IB_BRIDGE_PONG, number);
        }
        EXPECT_CLOSED(peer);
    }
    WAIT_EVENT("disconnected: the answer to a ping", 3);
    TEST_ASSERT_EQUAL_size_t(1, count_events("round trip:"));
}

/* LNK-30: the age of a copy: small while its peer talks, whatever it says; it grows while the peer is silent, and is
 * small again once it talks. In the status, the time follows the peer, and the copy is there as long as it exists. */
static void test_age(void) {
    peer_t* peer = start_copy(1000);

    for (int64_t end = now_ms() + WAIT_MS; status_of("heard") == NO_VALUE && now_ms() < end;) step();
    int64_t first = status_of("heard");
    TEST_ASSERT_TRUE(first != NO_VALUE && first <= ib_status_now());
    TEST_ASSERT_TRUE(status_of("delay") == NO_VALUE);

    /* The peer pings. The longest age seen is not looked at: this machine may be slow. */
    double smallest = 1000;
    for (int64_t end = now_ms() + 500; now_ms() < end;) {
        send_number(peer, IB_BRIDGE_PING, 1);
        step_for(20);
        while (take_message(peer)) TEST_ASSERT_EQUAL_INT(IB_BRIDGE_PONG, message.type);
        double age = age_of(guest);
        TEST_ASSERT_TRUE(age > 0);
        if (age < smallest) smallest = age;
    }
    TEST_ASSERT_TRUE(smallest < 0.1);
    TEST_ASSERT_TRUE(status_of("heard") >= first + 400 * (int64_t)1000000);

    /* It is silent: what it sent is read, then nothing moves but the age. */
    step_for(QUIET_MS);
    first = status_of("heard");
    double before = age_of(guest);
    step_for(600);
    TEST_ASSERT_TRUE(status_of("heard") == first);
    TEST_ASSERT_TRUE(age_of(guest) >= before + 0.5);
    TEST_ASSERT_TRUE(is_available());

    send_values(peer, 10, NO_VALUE, NULL, NO_VALUE);
    for (int64_t end = now_ms() + WAIT_MS; status_of("heard") == first && now_ms() < end;) step();
    TEST_ASSERT_TRUE(status_of("heard") > first);
    TEST_ASSERT_TRUE(age_of(guest) < before + 0.5);

    /* The peer has answered no PING: no delay yet. Once it has, the guest is told the delay too: the time a value may
     * wait for a round of the bridge, and half the round trip, which the peer makes long by answering late. */
    TEST_ASSERT_TRUE(delay_of(guest) == 0);
    uint64_t number = NEXT_PING(peer);
    step_for(600);
    send_number(peer, IB_BRIDGE_PONG, number);
    for (int64_t end = now_ms() + WAIT_MS; delay_of(guest) < 0.3 && now_ms() < end;) step();
    TEST_ASSERT_TRUE(delay_of(guest) >= 0.3 + IB_BRIDGE_TOPICS_PERIOD_MS / 1000.0);
    TEST_ASSERT_TRUE(delay_of(guest) < 5);

    /* The copy stops, and the age with it. */
    send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
    WAIT_EVENT("copy stopped:", 1);
    step_for(QUIET_MS);
    TEST_ASSERT_TRUE(status_of("heard") == NO_VALUE);
    TEST_ASSERT_FALSE(is_available());
    TEST_ASSERT_TRUE(age_of(guest) == 0);
    TEST_ASSERT_TRUE(delay_of(guest) == 0);
}

/* Wait until the delay of the hosted topic is at least this. */
static void wait_delay(double seconds, int line) {
    for (int64_t end = now_ms() + WAIT_MS; delay_of(host) < seconds && now_ms() < end;) step();
    UNITY_TEST_ASSERT(delay_of(host) >= seconds, line, "the delay");
}
#define WAIT_DELAY(seconds) wait_delay((seconds), __LINE__)

/* LNK-31: the delay of a topic that is sent: 0 before an answer, then half the round trip, which the peer makes long by
 * answering late; of two peers, the slowest; a peer that does not have the topic does not count; 0 once nobody has it. */
static void test_delay(void) {
    peer_t* slow = start_export(1000);
    step_for(QUIET_MS);
    TEST_ASSERT_TRUE(delay_of(host) == 0);
    TEST_ASSERT_TRUE(status_of("delay") == NO_VALUE);

    uint64_t number = NEXT_PING(slow);
    step_for(1000);
    send_number(slow, IB_BRIDGE_PONG, number);
    WAIT_DELAY(0.49);
    double delay = delay_of(host);
    TEST_ASSERT_TRUE(delay < 5);
    TEST_ASSERT_TRUE(age_of(host) == 0);

    /* A fast peer that has the topic too: the slow one is still the one told. */
    peer_t* fast = linked_peer(1001);
    fast->answers = true;
    NEXT_PING(fast);
    WAIT_EVENT("round trip:", 2);
    send_message(fast, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(fast, IB_BRIDGE_DEFINITION, topic);
    EXPECT(fast, IB_BRIDGE_VALUES, topic);
    step_for(50);
    TEST_ASSERT_TRUE(delay_of(host) == delay);

    /* The slow one has it no more. */
    send_message(slow, IB_BRIDGE_DROP, topic, NULL, 0);
    WAIT_EVENT("export stopped:", 1);
    for (int64_t end = now_ms() + WAIT_MS; delay_of(host) >= 0.49 && now_ms() < end;) {
        step();
        take_message(fast);
    }
    /* Never less than the time a value may wait for a round of the bridge. */
    TEST_ASSERT_TRUE(delay_of(host) >= IB_BRIDGE_TOPICS_PERIOD_MS / 1000.0);
    TEST_ASSERT_TRUE(delay_of(host) < 0.49);

    close_peer(fast);
    WAIT_EVENT("export stopped:", 2);
    step_for(QUIET_MS);
    TEST_ASSERT_TRUE(delay_of(host) == 0);
    TEST_ASSERT_TRUE(status_of("delay") == NO_VALUE);
}

/* LNK-32: a peer that reads nothing while much waits for it: one ping at most is kept behind what waits, and its own
 * pings are answered once, with the last number, when it reads again. */
static void test_pings_of_a_slow_peer(void) {
    enum { SIDE = 4096, SIZE = SIDE * SIDE };
    const sm_numpy_desc_t desc = {.dtype = SM_DTYPE_UINT8, .ndim = 2, .shape = {SIDE, SIDE}};

    uint8_t* image = calloc(1, SIZE);
    TEST_ASSERT_NOT_NULL(image);

    start_bridge();
    start_host("{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [4096, 4096], \"dtype\": \"uint8\" }");
    peer_t* peer = linked_peer(1000);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT(peer, IB_BRIDGE_VALUES, topic);

    /* More than the system keeps in its buffers: the bridge keeps the rest, far above 1 MiB. The buffer of the peer is
     * given a size: left to the system, it may grow (up to 32 MiB on some Linux) and take the whole image, and the bridge
     * then has nothing waiting. */
    const int room = 65536;
    TEST_ASSERT_EQUAL(0, setsockopt(peer->socket, SOL_SOCKET, SO_RCVBUF, &room, sizeof(room)));
    peer->is_paused = true;
    image[0] = 1;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &desc, image, SIZE));
    free(image);
    step_for(QUIET_MS);
    size_t before = peer->pings;
    for (uint64_t number = 1; number <= 5; number++) {
        send_number(peer, IB_BRIDGE_PING, number);
        step_for(2 * IB_BRIDGE_PING_PERIOD_MS);
    }

    peer->is_paused = false;
    EXPECT(peer, IB_BRIDGE_VALUES, topic);
    EXPECT(peer, IB_BRIDGE_PONG, "");
    TEST_ASSERT_TRUE(message.number == 5);

    /* Sent in the second and more that it was silent: those before it was seen as slow, the one that waited, and those
     * that came since it reads. Without the limit there would be more than twelve. */
    TEST_ASSERT_TRUE_MESSAGE(peer->pings - before <= 6, "pings were kept for a peer that reads nothing");
    EXPECT_NOTHING(peer);
}

/* ---- Helpers: the discovery ---- */

/* A UDP socket on any free port of an address; gives the port. */
static uint16_t open_udp(in_addr_t ip, int* descriptor) {
    struct sockaddr_in address = {.sin_family = AF_INET};
    socklen_t size = sizeof(address);

    address.sin_addr.s_addr = htonl(ip);
    *descriptor = socket(AF_INET, SOCK_DGRAM, 0);
    TEST_ASSERT_NOT_EQUAL(-1, *descriptor);
    TEST_ASSERT_EQUAL(0, bind(*descriptor, (const struct sockaddr*)&address, sizeof(address)));
    TEST_ASSERT_EQUAL(0, getsockname(*descriptor, (struct sockaddr*)&address, &size));
    TEST_ASSERT_NOT_EQUAL(-1, fcntl(*descriptor, F_SETFL, O_NONBLOCK));
    return ntohs(address.sin_port);
}

/* Start a bridge that announces itself to the test. */
static void start_discovery(bool discovery, uint16_t port, int period, const char* const* list, size_t count) {
    char text[32];
    const char* const to[] = {text};

    snprintf(text, sizeof(text), "127.0.0.1:%u", (unsigned)open_udp(INADDR_LOOPBACK, &announcer));
    ib_bridge_options_t options = {.group = "robot",
                                   .peers = list,
                                   .peer_count = count,
                                   .discovery = discovery,
                                   .discovery_port = port,
                                   .announce_period_ms = period,
                                   .announce_to = to,
                                   .announce_to_count = 1,
                                   .on_event = on_event,
                                   .user_data = events};
    set_key(&options);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_start(&options, &bridge), ib_last_error_message());
}

/* The same, with a listener for the bridge to connect to. */
static void start_found(void) {
    listen_as_peer(0);
    start_discovery(true, 0, ANNOUNCE_MS, NULL, 0);
    TEST_ASSERT_NOT_EQUAL(0, ib_bridge_discovery_port(bridge));
}

static void send_datagram(uint16_t port, const void* bytes, size_t size) {
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};

    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    TEST_ASSERT_EQUAL(size, sendto(announcer, bytes, size, 0, (const struct sockaddr*)&address, sizeof(address)));
}

/* Announce the test to the bridge, as a bridge that listens on this port. */
static void announce(uint64_t id, uint16_t port) {
    const ib_bridge_announcement_t announcement = {.id = id, .port = port, .group = "robot"};
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX];

    send_datagram(ib_bridge_discovery_port(bridge), bytes, ib_bridge_wire_announcement(bytes, &announcement));
}

/* Take an announcement of the bridge, if one came. */
static bool take_announcement(ib_bridge_announcement_t* announcement) {
    uint8_t bytes[128];

    ssize_t size = recv(announcer, bytes, sizeof(bytes), 0);
    if (size < 0) return false;
    TEST_ASSERT_TRUE_MESSAGE(ib_bridge_wire_decode_announcement(bytes, (size_t)size, announcement), "no announcement");
    return true;
}

static ib_bridge_announcement_t wait_announcement(void) {
    ib_bridge_announcement_t announcement = {0};
    bool came = false;

    for (int64_t end = now_ms() + WAIT_MS; !(came = take_announcement(&announcement)) && now_ms() < end;) step();
    TEST_ASSERT_TRUE_MESSAGE(came, "the bridge did not announce itself");
    return announcement;
}

/* Announce the test again and again: the bridge connects to it no more. */
static void expect_no_dial(uint64_t id, int64_t duration, int line) {
    for (int64_t end = now_ms() + duration; now_ms() < end;) {
        if (id != 0) announce(id, listener_port);
        step_for(ANNOUNCE_MS);
        UNITY_TEST_ASSERT(accept(listener, NULL, NULL) == -1, line, "the bridge connected");
    }
}
#define EXPECT_NO_DIAL(id, duration) expect_no_dial((id), (duration), __LINE__)

/* ---- Tests: the discovery ---- */

/* LNK-33: the bridge announces its id, its TCP port and its group at each period, from its start; once a second when no
 * period is given. */
static void test_announces(void) {
    start_discovery(true, 0, 100, NULL, 0);
    const char* listening = strstr(events, "listening:");
    TEST_ASSERT_NOT_NULL(listening);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(listening, "\ndiscovery:"), events);

    ib_bridge_announcement_t own = wait_announcement();
    TEST_ASSERT_EQUAL_UINT16(ib_bridge_port(bridge), own.port);
    TEST_ASSERT_EQUAL_STRING("robot", own.group);
    peer_t* peer = connect_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    TEST_ASSERT_TRUE(message.id == own.id);

    size_t count = 0;
    while (take_announcement(&own)) {
    }
    for (int64_t end = now_ms() + 1000; now_ms() < end;) {
        step();
        while (take_announcement(&own)) count++;
    }
    TEST_ASSERT_TRUE(count >= 5 && count <= 11);

    ib_bridge_stop(bridge);
    bridge = NULL;
    close(announcer);
    start_discovery(true, 0, 0, NULL, 0);
    wait_announcement();
    int64_t first = now_ms();
    wait_announcement();
    TEST_ASSERT_TRUE(now_ms() - first >= 900);
    TEST_ASSERT_TRUE(now_ms() - first < 3000);
}

/* LNK-34: a bridge of the group that is heard is told once, and connected to at the port it announced; it is greeted as
 * any peer, and asked for what is wanted. Heard again, before its greeting or after, it is not connected to again. */
static void test_found(void) {
    char expected[64];

    start_found();
    start_guest();
    EXPECT_NO_DIAL(0, QUIET_MS);

    announce(1000, listener_port);
    peer_t* peer = accept_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    EXPECT_NO_DIAL(1000, IB_BRIDGE_RETRY_MS + QUIET_MS);
    send_hello(peer, 1000);
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));

    EXPECT_NO_DIAL(1000, QUIET_MS);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(1, count_events("found:"));
    snprintf(expected, sizeof(expected), "127.0.0.1:%u", (unsigned)listener_port);
    TEST_ASSERT_EQUAL_STRING(expected, found_at);
}

/* LNK-35: what is no announcement of a bridge of the group is ignored without a word: another group, another version,
 * another magic, one cut short, one too long, random bytes, nothing, and the bridge's own. Then a good one is heard. */
static void test_ignored_announcements(void) {
    ib_bridge_announcement_t announcement = {.id = 1000, .group = "robot2"};
    uint8_t good[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX];
    uint8_t bytes[2000] = {0};

    start_found();
    uint16_t port = ib_bridge_discovery_port(bridge);
    announcement.port = listener_port;
    send_datagram(port, bytes, ib_bridge_wire_announcement(bytes, &announcement));

    snprintf(announcement.group, sizeof(announcement.group), "robot");
    size_t size = ib_bridge_wire_announcement(good, &announcement);
    memcpy(bytes, good, size);
    bytes[4] = IB_BRIDGE_WIRE_VERSION + 1;
    send_datagram(port, bytes, size);
    memcpy(bytes, good, size);
    bytes[3] = 'K';
    send_datagram(port, bytes, size);
    send_datagram(port, good, size - 1);
    memcpy(bytes, good, size);
    send_datagram(port, bytes, size + 1);
    send_datagram(port, bytes, sizeof(bytes));
    send_datagram(port, bytes, 0);
    for (size_t i = 0; i < 40; i++) bytes[i] = (uint8_t)(i * 167 + 13);
    send_datagram(port, bytes, 40);

    ib_bridge_announcement_t own = wait_announcement();
    own.port = listener_port;
    send_datagram(port, bytes, ib_bridge_wire_announcement(bytes, &own));

    EXPECT_NO_DIAL(0, QUIET_MS);
    TEST_ASSERT_EQUAL_size_t(0, count_events("found:"));
    TEST_ASSERT_EQUAL_size_t(0, count_events("refused:"));

    send_datagram(port, good, size);
    accept_peer();
    TEST_ASSERT_EQUAL_size_t(1, count_events("found:"));
}

/* LNK-36: a bridge that is linked by a connection of its own is not connected to when it is heard. */
static void test_heard_when_linked(void) {
    start_found();
    peer_t* peer = linked_peer(1000);

    EXPECT_NO_DIAL(1000, IB_BRIDGE_RETRY_MS + QUIET_MS);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("found:"));
}

/* LNK-37: a bridge that was found and is lost is not connected to again by itself, but when it is heard again. One that
 * is heard all the time and can't be talked to is tried once a second, and its fault is told once. */
static void test_found_again(void) {
    start_found();
    announce(1000, listener_port);
    peer_t* peer = accept_peer();
    send_hello(peer, 1000);
    WAIT_EVENT("\nconnected:", 1);
    close_peer(peer);
    WAIT_EVENT("disconnected:", 1);

    EXPECT_NO_DIAL(0, IB_BRIDGE_RETRY_MS + 2 * QUIET_MS);
    announce(1000, listener_port);
    peer = accept_peer();
    send_hello(peer, 1000);
    WAIT_EVENT("\nconnected:", 2);
    close_peer(peer);
    WAIT_EVENT("disconnected:", 2);

    int tries = 0;
    for (int64_t end = now_ms() + 2 * IB_BRIDGE_RETRY_MS + QUIET_MS; now_ms() < end;) {
        announce(2000, listener_port);
        step_for(20);
        int descriptor = accept(listener, NULL, NULL);
        if (descriptor < 0) continue;

        tries++;
        peer = add_peer(descriptor);
        send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
        EXPECT_CLOSED(peer);
    }
    TEST_ASSERT_TRUE(tries == 2 || tries == 3);
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused: no greeting"));

    /* Nobody at the port that is announced: nothing is told. */
    close(listener);
    listener = -1;
    for (int i = 0; i < 5; i++) {
        announce(3000, listener_port);
        step_for(20);
    }
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused:"));
    TEST_ASSERT_EQUAL_size_t(3, count_events("found:"));
}

/* LNK-38: the two bridges hear each other and each connects to the other: one connection stays, the one that the smaller
 * id started, and it is the only one for as long as both go on announcing themselves. Once it is lost, the bridge
 * connects again. */
static void test_found_by_both(void) {
    for (int turn = 0; turn < 2; turn++) {
        bool test_is_smaller = turn == 1;
        events[0] = '\0';

        start_found();
        uint64_t own = wait_announcement().id;
        uint64_t id = test_is_smaller ? own - 1 : own + 1;
        TEST_ASSERT_TRUE(id != 0); /* wrong once in 2^63 */

        announce(id, listener_port);
        peer_t* of_bridge = accept_peer();
        peer_t* of_test = connect_peer();
        EXPECT(of_bridge, IB_BRIDGE_HELLO, "robot");
        EXPECT(of_test, IB_BRIDGE_HELLO, "robot");

        /* The one to be closed is ready first: the harder order. */
        peer_t* kept = test_is_smaller ? of_test : of_bridge;
        peer_t* closed = test_is_smaller ? of_bridge : of_test;
        send_hello(closed, id);
        WAIT_EVENT("\nconnected:", 1);
        send_hello(kept, id);
        EXPECT_CLOSED(closed);
        WAIT_EVENT("\nconnected:", 2);

        EXPECT_NO_DIAL(id, 3 * IB_BRIDGE_RETRY_MS);
        EXPECT_NOTHING(kept);
        TEST_ASSERT_EQUAL_size_t(2, count_events("\nconnected:"));
        TEST_ASSERT_EQUAL_size_t(1, count_events("disconnected:"));

        close_peer(kept);
        WAIT_EVENT("disconnected:", 2);
        announce(id, listener_port);
        close_peer(accept_peer());

        ib_bridge_stop(bridge);
        bridge = NULL;
        close(listener);
        listener = -1;
        close(announcer);
        announcer = -1;
    }
}

/* LNK-39: a peer given by the user that is heard too: one connection, before and after its greeting; and it is still
 * connected to again by itself once lost. */
static void test_given_and_found(void) {
    char text[32];
    const char* const list[] = {text};

    snprintf(text, sizeof(text), "127.0.0.1:%u", (unsigned)listen_as_peer(0));
    start_discovery(true, 0, ANNOUNCE_MS, list, 1);

    announce(1000, listener_port);
    peer_t* peer = accept_peer();
    EXPECT_NO_DIAL(1000, QUIET_MS);
    send_hello(peer, 1000);
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    EXPECT_NO_DIAL(1000, IB_BRIDGE_RETRY_MS + QUIET_MS);
    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));

    close_peer(peer);
    peer = accept_peer(); /* without an announcement */
    send_hello(peer, 1000);
    WAIT_EVENT("\nconnected:", 2);
    EXPECT_NO_DIAL(1000, IB_BRIDGE_RETRY_MS + QUIET_MS);
    TEST_ASSERT_EQUAL_size_t(2, count_events("\nconnected:"));
}

/* LNK-40: the UDP port is taken by a program that does not share it: told once, and the bridge works without discovery,
 * with a peer that is given and with one that connects. */
static void test_discovery_port_taken(void) {
    char text[32];
    const char* const list[] = {text};
    ib_bridge_announcement_t announcement;
    int other = -1;

    uint16_t port = open_udp(INADDR_ANY, &other);
    snprintf(text, sizeof(text), "127.0.0.1:%u", (unsigned)listen_as_peer(0));
    start_discovery(true, port, ANNOUNCE_MS, list, 1);
    TEST_ASSERT_EQUAL_UINT16(0, ib_bridge_discovery_port(bridge));

    peer_t* peer = accept_peer();
    send_hello(peer, 1000);
    WAIT_EVENT("\nconnected:", 1);
    linked_peer(1001);
    step_for(QUIET_MS);
    close(other);

    TEST_ASSERT_EQUAL_size_t(1, count_events("discovery failed: "));
    TEST_ASSERT_EQUAL_size_t(0, count_events("discovery:"));
    TEST_ASSERT_FALSE(take_announcement(&announcement));
}

/* LNK-41: without discovery nothing is announced, no port is taken, and nobody is heard. */
static void test_discovery_off(void) {
    ib_bridge_announcement_t announcement = {.id = 1000, .group = "robot"};
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX];
    int other = -1;

    uint16_t port = open_udp(INADDR_ANY, &other); /* one that is free once closed */
    close(other);
    announcement.port = listen_as_peer(0);
    start_discovery(false, port, ANNOUNCE_MS, NULL, 0);
    TEST_ASSERT_EQUAL_UINT16(0, ib_bridge_discovery_port(bridge));

    for (int i = 0; i < 5; i++) {
        send_datagram(port, bytes, ib_bridge_wire_announcement(bytes, &announcement));
        EXPECT_NO_DIAL(0, ANNOUNCE_MS);
    }
    TEST_ASSERT_FALSE(take_announcement(&announcement));
    TEST_ASSERT_EQUAL_size_t(0, count_events("discovery"));
    TEST_ASSERT_EQUAL_size_t(0, count_events("found:"));
}

/* LNK-42: a wrong address to announce to is refused, and nothing is left behind. The broadcast addresses of this machine
 * are looked for, and not sent to: 255.255.255.255 first, none of the machine alone, never more than asked for. */
static void test_addresses_to_announce_to(void) {
    const char* const wrong[] = {"127.0.0.1:0"};
    struct in_addr addresses[IB_BRIDGE_BROADCASTS_MAX];
    ib_bridge_options_t options = {.group = "robot", .discovery = true, .announce_to = wrong, .announce_to_count = 1};

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_start(&options, &bridge));
    TEST_ASSERT_NULL(bridge);
    start_bridge();

    size_t count = ib_bridge_discovery_broadcasts(addresses, IB_BRIDGE_BROADCASTS_MAX);
    TEST_ASSERT_TRUE(count >= 1 && count <= IB_BRIDGE_BROADCASTS_MAX);
    TEST_ASSERT_EQUAL_HEX32(INADDR_BROADCAST, ntohl(addresses[0].s_addr));
    for (size_t i = 1; i < count; i++) {
        uint32_t address = ntohl(addresses[i].s_addr);
        TEST_ASSERT_TRUE(address != INADDR_BROADCAST && address != INADDR_ANY && address >> 24 != 127);
    }
    TEST_ASSERT_EQUAL_size_t(1, ib_bridge_discovery_broadcasts(addresses, 1));
}

/* LNK-43: more bridges than the bridge can remember: the last ones are ignored, and it goes on; once the others are
 * silent, their places are given again. */
static void test_too_many_found(void) {
    start_found();
    close(listener); /* nobody there: no connection is kept */
    listener = -1;

    for (uint64_t id = 1; id <= IB_BRIDGE_FOUND_MAX + 10; id++) {
        announce(id, listener_port);
        step();
    }
    step_for(ANNOUNCE_MS);
    TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_FOUND_MAX, count_events("found:"));

    step_for(12 * ANNOUNCE_MS);
    listen_as_peer(0);
    announce(1000, listener_port);
    send_hello(accept_peer(), 1000);
    WAIT_EVENT("\nconnected:", 1);
    TEST_ASSERT_EQUAL_size_t(IB_BRIDGE_FOUND_MAX + 1, count_events("found:"));
}

/* ---- Tests: the key of the group ---- */

#define KEY "correct horse battery"
#define OTHER_KEY "correct horse batterz"

/* Two bridges that have the same key. */
static void use_key(void) {
    bridge_key = KEY;
    test_key = KEY;
}

/* A peer up to its proof: the bridge has given its own, and waits. */
static peer_t* unproven(peer_t* peer, uint64_t id) {
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    send_hello(peer, id);
    EXPECT(peer, IB_BRIDGE_PROOF, "");
    return peer;
}

/* Give the proof of another key. */
static void prove_wrongly(peer_t* peer) {
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];

    make_proof(peer, OTHER_KEY, proof);
    send_proof(peer, proof);
}

static void end_bridge(void) {
    stop_guest();
    ib_bridge_stop(bridge);
    bridge = NULL;
    for (int i = 0; i < PEERS; i++) {
        if (peers[i].socket >= 0) close_peer(&peers[i]);
    }
    if (listener >= 0) close(listener);
    listener = -1;
    events[0] = '\0';
}

/* LNK-44: the same key, another key, a key on one side only, no key: connected and at work, or refused with the reason;
 * with the bridge that connects, and with the one that is connected to. */
static void test_keys(void) {
    const struct {
        const char* of_bridge;
        const char* of_test;
        const char* why; /* NULL: connected */
    } cases[] = {
        {KEY, KEY, NULL},
        {KEY, OTHER_KEY, "refused: it has another key"},
        {KEY, NULL, "refused: it has no key, and this bridge has one"},
        {NULL, KEY, "refused: it has a key, and this bridge has none"},
        {NULL, NULL, NULL},
    };

    for (size_t i = 0; i < 2 * sizeof(cases) / sizeof(cases[0]); i++) {
        bool bridge_connects = i % 2;
        const char* why = cases[i / 2].why;
        bridge_key = cases[i / 2].of_bridge;
        test_key = cases[i / 2].of_test;

        if (bridge_connects)
            start_with_listener();
        else
            start_bridge();
        start_guest();

        peer_t* peer = bridge_connects ? accept_peer() : connect_peer();
        EXPECT(peer, IB_BRIDGE_HELLO, "robot");
        TEST_ASSERT_EQUAL(bridge_key != NULL, message.has_key);
        send_hello(peer, 1000);
        if (bridge_key && test_key) {
            EXPECT(peer, IB_BRIDGE_PROOF, "");
            prove(peer);
        }

        if (why) {
            EXPECT_CLOSED_AT_ONCE(peer);
            WAIT_EVENT(why, 1);
            TEST_ASSERT_EQUAL_size_t(1, count_events("refused:"));
            TEST_ASSERT_EQUAL_size_t(0, count_events("\nconnected:"));
        } else {
            EXPECT(peer, IB_BRIDGE_WANT, topic);
            send_definition(peer, topic, SENT_FIELDS);
            WAIT_EVENT("copy started:", 1);
            send_values(peer, 7, 8, NULL, NO_VALUE);
            WAIT_INT(guest, "i", 7);
            NEXT_PING(peer);
            TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));
            TEST_ASSERT_EQUAL_size_t(0, count_events("refused:"));
        }
        end_bridge();
    }
}

/* LNK-45: the bridge gives the proof of the spec, and sends nothing else until the one of the peer is right: no WANT for
 * the topic that is wanted, no PING. Its challenge is another one at each connection. */
static void test_nothing_before_the_proof(void) {
    uint8_t expected[IB_BRIDGE_DIGEST_SIZE];

    use_key();
    start_bridge();
    start_guest();

    peer_t* peer = unproven(connect_peer(), 1000);
    const ib_bridge_side_t ourself = {.id = peer->id, .challenge = peer->challenge};
    const ib_bridge_side_t other = {.id = peer->bridge_id, .challenge = peer->bridge_challenge};
    ib_bridge_proof((const uint8_t*)KEY, strlen(KEY), &other, &ourself, "robot", expected);
    TEST_ASSERT_EQUAL_size_t(sizeof(expected), message.body_size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, message.body, sizeof(expected));

    EXPECT_NOTHING(peer);
    TEST_ASSERT_EQUAL_size_t(0, peer->pings);
    TEST_ASSERT_EQUAL_size_t(0, count_events("\nconnected:"));

    prove(peer);
    EXPECT(peer, IB_BRIDGE_WANT, topic);
    NEXT_PING(peer);

    peer_t* second = connect_peer();
    EXPECT(second, IB_BRIDGE_HELLO, "robot");
    TEST_ASSERT_TRUE(peer->bridge_id == second->bridge_id);
    TEST_ASSERT_FALSE(ib_bridge_digest_is_same(peer->bridge_challenge, second->bridge_challenge));
}

/* LNK-46: a wrong proof is refused, by one bit or by all, and what follows it in the same bytes is not looked at. The
 * reason is told once for a bridge that comes back; the right proof is then accepted. */
static void test_wrong_proofs(void) {
    use_key();
    start_bridge();
    start_host(FIELDS);

    for (int i = 0; i < 4; i++) {
        uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE + IB_BRIDGE_WIRE_HEAD_MAX];
        uint8_t proof[IB_BRIDGE_DIGEST_SIZE] = {0};

        peer_t* peer = unproven(connect_peer(), 1000);
        if (i < 3) make_proof(peer, i == 2 ? OTHER_KEY : KEY, proof);
        if (i == 0) proof[0] ^= 0x80;
        if (i == 1) proof[31] ^= 1;

        size_t size = ib_bridge_wire_proof(bytes, proof);
        size += ib_bridge_wire_head(bytes + size, IB_BRIDGE_WANT, topic, 0);
        send_bytes(peer, bytes, size);
        EXPECT_CLOSED_AT_ONCE(peer);
    }
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused: it has another key"));
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused:"));
    TEST_ASSERT_EQUAL_size_t(0, count_events("connected:"));
    TEST_ASSERT_EQUAL_size_t(0, count_events("export started:"));

    linked_peer(1000);
}

/* LNK-47: any other message in the place of the proof closes the connection, from its first byte: a large one is not
 * waited for. So does a proof before the HELLO. A proof cut in two is waited for. */
static void test_other_messages_before_the_proof(void) {
    use_key();
    start_bridge();
    start_host(FIELDS);
    peer_t* good = linked_peer(1);

    for (uint8_t type = 0; type <= 10; type++) {
        if (type == IB_BRIDGE_PROOF) continue;
        peer_t* peer = unproven(connect_peer(), 1000);
        int64_t start = now_ms();
        send_bytes(peer, &type, 1);
        EXPECT_CLOSED_AT_ONCE(peer);
        TEST_ASSERT_TRUE_MESSAGE(now_ms() - start < IB_BRIDGE_GREETING_MS / 2, "the rest of the message was waited for");
    }

    peer_t* peer = connect_peer();
    const uint8_t values = IB_BRIDGE_VALUES;
    int64_t start = now_ms();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    send_bytes(peer, &values, 1);
    EXPECT_CLOSED_AT_ONCE(peer);
    TEST_ASSERT_TRUE_MESSAGE(now_ms() - start < IB_BRIDGE_GREETING_MS / 2, "the rest of the message was waited for");

    peer = unproven(connect_peer(), 1000);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT_CLOSED_AT_ONCE(peer);
    peer = unproven(connect_peer(), 1000);
    send_values(peer, 99, NO_VALUE, NULL, NO_VALUE);
    EXPECT_CLOSED_AT_ONCE(peer);
    TEST_ASSERT_EQUAL_INT64(5, read_int(host, "i"));
    TEST_ASSERT_TRUE(count_events("refused: no proof of the key") >= 1);

    peer = connect_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    prove(peer);
    EXPECT_CLOSED_AT_ONCE(peer);
    WAIT_EVENT("refused: no greeting", 2); /* with the one above */

    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];
    uint8_t bytes[IB_BRIDGE_WIRE_PROOF_SIZE];
    peer = unproven(connect_peer(), 1000);
    make_proof(peer, KEY, proof);
    ib_bridge_wire_proof(bytes, proof);
    send_bytes(peer, bytes, sizeof(bytes) - 1);
    EXPECT_NOTHING(peer);
    send_bytes(peer, bytes + sizeof(bytes) - 1, 1);
    WAIT_EVENT("\nconnected:", 2);

    TEST_ASSERT_EQUAL_size_t(0, count_events("disconnected:"));
    EXPECT_NOTHING(good);
}

/* LNK-48: a proof that is not asked for closes the connection: without a key, before and after the greeting; with one,
 * given twice. */
static void test_proof_not_asked_for(void) {
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE] = {0};

    start_bridge();
    peer_t* peer = connect_peer();
    send_proof(peer, proof);
    EXPECT_CLOSED(peer);
    WAIT_EVENT("refused: no greeting", 1);

    peer = linked_peer(1000);
    send_proof(peer, proof);
    EXPECT_CLOSED(peer);
    WAIT_EVENT("disconnected: a proof of the key that was not asked for", 1);
    end_bridge();

    use_key();
    start_bridge();
    peer = linked_peer(1000);
    prove(peer);
    EXPECT_CLOSED(peer);
    WAIT_EVENT("disconnected: a proof of the key that was not asked for", 1);
}

/* LNK-49: the right proof of an earlier connection, sent again with the same HELLO, is refused. */
static void test_replay(void) {
    uint8_t proof[IB_BRIDGE_DIGEST_SIZE];
    uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE];

    use_key();
    start_bridge();
    peer_t* peer = unproven(connect_peer(), 1000);
    make_proof(peer, KEY, proof);
    memcpy(challenge, peer->challenge, sizeof(challenge));
    send_proof(peer, proof);
    WAIT_EVENT("\nconnected:", 1);
    close_peer(peer);
    WAIT_EVENT("disconnected:", 1);

    peer = connect_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    send_hello_with(peer, 1000, challenge);
    EXPECT(peer, IB_BRIDGE_PROOF, "");
    send_proof(peer, proof);
    EXPECT_CLOSED_AT_ONCE(peer);
    WAIT_EVENT("refused: it has another key", 1);
    TEST_ASSERT_EQUAL_size_t(1, count_events("\nconnected:"));
}

/* LNK-50: the bridge is made to answer its own challenge: on another connection, then on the same one. What it gives is
 * not taken back as the proof of a peer. Its own HELLO sent back is refused before any proof. */
static void test_reflection(void) {
    uint8_t stolen[IB_BRIDGE_DIGEST_SIZE];

    use_key();
    start_bridge();

    /* The thief has no key. The proof that `victim` waits for differs from the stolen one by the order of the ids only. */
    peer_t* victim = connect_peer();
    peer_t* oracle = connect_peer();
    EXPECT(victim, IB_BRIDGE_HELLO, "robot");
    EXPECT(oracle, IB_BRIDGE_HELLO, "robot");
    send_hello_with(oracle, 1000, victim->bridge_challenge);
    EXPECT(oracle, IB_BRIDGE_PROOF, "");
    memcpy(stolen, message.body, sizeof(stolen));
    send_hello_with(victim, 1000, oracle->bridge_challenge);
    EXPECT(victim, IB_BRIDGE_PROOF, "");
    send_proof(victim, stolen);
    EXPECT_CLOSED_AT_ONCE(victim);

    peer_t* mirror = connect_peer();
    EXPECT(mirror, IB_BRIDGE_HELLO, "robot");
    send_hello_with(mirror, 1001, mirror->bridge_challenge);
    EXPECT(mirror, IB_BRIDGE_PROOF, "");
    memcpy(stolen, message.body, sizeof(stolen));
    send_proof(mirror, stolen);
    EXPECT_CLOSED_AT_ONCE(mirror);

    mirror = connect_peer();
    EXPECT(mirror, IB_BRIDGE_HELLO, "robot");
    send_hello_with(mirror, mirror->bridge_id, mirror->bridge_challenge);
    EXPECT_CLOSED_AT_ONCE(mirror);

    TEST_ASSERT_EQUAL_size_t(0, count_events("connected:"));
}

/* LNK-51: a HELLO with the id of a peer that is connected changes nothing for that peer, before its proof and after a
 * wrong one, whichever id is the smaller, and whether it comes before or after that peer. With the right proof, the rule of the two connections holds as without a key. */
static void test_stolen_id(void) {
    for (int turn = 0; turn < 2; turn++) {
        bool test_is_smaller = turn == 1; /* the connection that the thief starts would then be the one kept */

        use_key();
        start_with_listener();
        start_guest();
        peer_t* peer = accept_peer();
        EXPECT(peer, IB_BRIDGE_HELLO, "robot");
        uint64_t id = test_is_smaller ? message.id - 1 : message.id + 1;
        TEST_ASSERT_TRUE(id != 0); /* wrong once in 2^63 */
        send_hello(peer, id);
        EXPECT(peer, IB_BRIDGE_PROOF, "");
        peer_t* thief = unproven(connect_peer(), id); /* it is there first, and waits */
        prove(peer);
        EXPECT(peer, IB_BRIDGE_WANT, topic);
        send_definition(peer, topic, SENT_FIELDS);
        WAIT_EVENT("copy started:", 1);

        EXPECT_NOTHING(peer);
        prove_wrongly(thief);
        EXPECT_CLOSED_AT_ONCE(thief);
        thief = unproven(connect_peer(), id);
        EXPECT_NOTHING(peer);
        prove_wrongly(thief);
        EXPECT_CLOSED_AT_ONCE(thief);
        EXPECT_NOTHING(peer);
        TEST_ASSERT_TRUE(is_available());
        TEST_ASSERT_EQUAL_size_t(0, count_events("disconnected:"));
        TEST_ASSERT_EQUAL_size_t(0, count_events("copy stopped:"));

        peer_t* second = unproven(connect_peer(), id);
        prove(second);
        EXPECT_CLOSED(test_is_smaller ? peer : second);
        TEST_ASSERT_EQUAL_size_t(test_is_smaller ? 2 : 1, count_events("\nconnected:"));
        end_bridge();
    }
}

/* LNK-52: a peer given by the user that is refused for its key is tried again each second, and told once; what it said of
 * its id without a proof, the one of a peer that is connected or the one of the bridge, does not stop it. Once it has the
 * right key it is connected. */
static void test_given_peer_refused(void) {
    use_key();
    start_with_listener();
    linked_peer(1000);

    for (int i = 0; i < 2; i++) {
        peer_t* peer = unproven(accept_peer(), i == 0 ? 1000 : 1001);
        prove_wrongly(peer);
        EXPECT_CLOSED_AT_ONCE(peer);
    }
    TEST_ASSERT_EQUAL_size_t(1, count_events("refused: it has another key"));

    peer_t* peer = accept_peer();
    EXPECT(peer, IB_BRIDGE_HELLO, "robot");
    send_hello(peer, message.id);
    EXPECT_CLOSED_AT_ONCE(peer);
    WAIT_EVENT("refused: it is this bridge itself", 1);

    prove(unproven(accept_peer(), 1001));
    WAIT_EVENT("\nconnected:", 2);
    TEST_ASSERT_EQUAL_size_t(0, count_events("disconnected:"));
}

/* LNK-53: bridges of the group with another key, that are heard and that connect, again and again and in turn: each is
 * told once. Meanwhile a peer that gives no proof is refused after the time of a greeting. */
static void test_found_refused(void) {
    use_key();
    start_found();
    int64_t start = now_ms();
    peer_t* silent = unproven(connect_peer(), 4000);

    int tries = 0;
    for (int64_t end = now_ms() + 2 * IB_BRIDGE_RETRY_MS + QUIET_MS; now_ms() < end;) {
        announce(2000, listener_port);
        step_for(ANNOUNCE_MS);
        for (uint64_t id = 2000; id <= 3000; id += 1000) {
            peer_t* peer = unproven(connect_peer(), id);
            prove_wrongly(peer);
            EXPECT_CLOSED_AT_ONCE(peer);

            /* The last reason of a machine is not told again: another one comes between. */
            if (id == 3000) continue;
            peer = connect_peer();
            send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
            EXPECT_CLOSED(peer);
        }

        int descriptor = accept(listener, NULL, NULL);
        if (descriptor < 0) continue;
        tries++;
        peer_t* peer = unproven(add_peer(descriptor), 2000);
        prove_wrongly(peer);
        EXPECT_CLOSED_AT_ONCE(peer);
    }
    TEST_ASSERT_TRUE(tries == 2 || tries == 3);
    TEST_ASSERT_EQUAL_size_t(1, count_events("found:"));
    TEST_ASSERT_EQUAL_size_t(2, count_events("refused: it has another key"));

    EXPECT_CLOSED_AT_ONCE(silent);
    TEST_ASSERT_TRUE(now_ms() - start >= IB_BRIDGE_GREETING_MS - QUIET_MS);
    WAIT_EVENT("refused: no proof of the key in time", 1);
}

/* LNK-54: a key of 1 byte and one of 256 are accepted; a longer one, a size without a key and a key without a size are
 * refused, and nothing is left behind. */
static void test_wrong_keys(void) {
    uint8_t key[IB_BRIDGE_KEY_MAX + 1];
    const struct {
        const uint8_t* key;
        size_t size;
        ib_err_t expected;
    } cases[] = {{key, 0, IB_ERR_INVALID_ARGUMENT}, {NULL, 5, IB_ERR_INVALID_ARGUMENT}, {key, sizeof(key), IB_ERR_INVALID_ARGUMENT}, {key, 1, IB_OK}, {key, IB_BRIDGE_KEY_MAX, IB_OK}};

    memset(key, 'k', sizeof(key));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ib_bridge_options_t options = {.group = "robot", .key = cases[i].key, .key_size = cases[i].size};

        TEST_ASSERT_EQUAL_HEX(cases[i].expected, ib_bridge_start(&options, &bridge));
        if (cases[i].expected != IB_OK) TEST_ASSERT_NULL(bridge);
        ib_bridge_stop(bridge);
        bridge = NULL;
    }
}

/* ---- Tests: the signatures ---- */

/* LNK-55: with a key, the side of a guest from its first message to its last, each one signed, both ways: WANT, DEFINITION,
 * VALUES, PING, PONG, GONE, DROP. The signatures of the bridge are checked as they come. */
static void test_signed_guest(void) {
    use_key();
    peer_t* peer = start_copy(1000);

    send_values(peer, 7, 8, NULL, NO_VALUE);
    WAIT_INT(guest, "i", 7);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "n", 99));
    EXPECT_VALUES(peer, NO_VALUE, 99, NULL, NO_VALUE);

    send_number(peer, IB_BRIDGE_PONG, NEXT_PING(peer));
    WAIT_EVENT("round trip:", 1);
    send_number(peer, IB_BRIDGE_PING, 42);
    EXPECT(peer, IB_BRIDGE_PONG, "");
    TEST_ASSERT_TRUE(message.number == 42);

    send_message(peer, IB_BRIDGE_GONE, topic, NULL, 0);
    WAIT_EVENT("copy stopped:", 1);
    send_definition(peer, topic, SENT_FIELDS);
    WAIT_EVENT("copy started:", 2);
    stop_guest();
    EXPECT(peer, IB_BRIDGE_DROP, topic);

    EXPECT_NOTHING(peer);
    TEST_ASSERT_TRUE(peer->signs && peer->checks);
    TEST_ASSERT_TRUE(peer->sent.count == 6);
    TEST_ASSERT_TRUE(peer->received.count == 4 + peer->pings);
    TEST_ASSERT_EQUAL_size_t(0, count_events("disconnected:"));
}

/* LNK-56: the same for the side of a host. */
static void test_signed_host(void) {
    const uint8_t zeros[4] = {0};

    use_key();
    peer_t* peer = start_export(1000);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 500));
    EXPECT_VALUES(peer, 500, NO_VALUE, NULL, NO_VALUE);
    send_values(peer, NO_VALUE, 66, NULL, NO_VALUE);
    WAIT_INT(host, "n", 66);
    EXPECT_VALUES(peer, NO_VALUE, 66, NULL, NO_VALUE);

    send_number(peer, IB_BRIDGE_PONG, NEXT_PING(peer));
    WAIT_EVENT("round trip:", 1);
    send_number(peer, IB_BRIDGE_PING, 42);
    EXPECT(peer, IB_BRIDGE_PONG, "");

    send_message(peer, IB_BRIDGE_DROP, topic, NULL, 0);
    WAIT_EVENT("export stopped:", 1);
    send_message(peer, IB_BRIDGE_WANT, topic, NULL, 0);
    EXPECT(peer, IB_BRIDGE_DEFINITION, topic);
    EXPECT_VALUES(peer, 500, 66, zeros, NO_VALUE);
    stop_host();
    EXPECT(peer, IB_BRIDGE_GONE, topic);

    EXPECT_NOTHING(peer);
    TEST_ASSERT_TRUE(peer->sent.count == 6);
    TEST_ASSERT_TRUE(peer->received.count == 8 + peer->pings);
    TEST_ASSERT_EQUAL_size_t(0, count_events("disconnected:"));
}

/* A VALUES as it goes on the network, with a signature of a signer. */
static size_t make_signed_values(uint8_t bytes[LOG_SIZE], ib_bridge_signer_t* signer, int64_t i, int64_t n) {
    uint8_t block[128];
    size_t body_size = make_block(block, i, n, NULL, NO_VALUE);
    size_t size = ib_bridge_wire_head(bytes, IB_BRIDGE_VALUES, topic, body_size);

    memcpy(bytes + size, block, body_size);
    size += body_size;
    ib_bridge_sign(signer, bytes, size, NULL, 0, bytes + size);
    return size + IB_BRIDGE_DIGEST_SIZE;
}

/* A peer with the key and a topic that holds i = 10 and n = 20, sent by it; on the side of a host, or of a guest. */
static peer_t* start_signed(bool is_host) {
    use_key();
    peer_t* peer = is_host ? start_export(1000) : start_copy(1000);

    send_values(peer, 10, 20, NULL, NO_VALUE);
    WAIT_INT(is_host ? host : guest, "n", 20);
    return peer;
}

/* The bridge closes the connection for a wrong signature, says it once, and the topic has the values it had all along. */
static void expect_signature_refused(peer_t* peer, bool is_host, const char* what, int line) {
    for (int64_t end = now_ms() + WAIT_MS; !peer->has_ended && now_ms() < end;) {
        step();
        int64_t i = read_int(is_host ? host : guest, "i");
        int64_t n = read_int(is_host ? host : guest, "n");
        bool is_gone = !is_host && (i == NO_VALUE || n == NO_VALUE); /* the copy stops with the connection */
        UNITY_TEST_ASSERT(is_gone || (i == 10 && n == 20), line, what);
    }
    UNITY_TEST_ASSERT(peer->has_ended, line, what);
    step_for(20);

    UNITY_TEST_ASSERT_EQUAL_INT(1, count_events("disconnected: a message with a wrong signature"), line, what);
    UNITY_TEST_ASSERT_EQUAL_INT(1, count_events("disconnected:"), line, what);
    UNITY_TEST_ASSERT_EQUAL_INT(1, count_events(is_host ? "export stopped:" : "copy stopped:"), line, what);
    if (is_host) {
        UNITY_TEST_ASSERT_EQUAL_INT64(10, read_int(host, "i"), line, what);
        UNITY_TEST_ASSERT_EQUAL_INT64(20, read_int(host, "n"), line, what);
    }
    stop_host();
    end_bridge();
}

/* LNK-57: what a machine between the two bridges can do to the messages closes the connection and changes nothing, on the side
 * of a host and on the one of a guest: a bit of the signature or of a value changed, no signature, a message given again,
 * left out, or swapped with the next one, and a message of the bridge sent back to it, under the number it had. */
static void test_wrong_signatures(void) {
    const char* const cases[] = {"a bit of the signature", "a value", "no signature", "given again", "left out", "swapped", "sent back"};
    enum { SIGNATURE, VALUE, NONE, AGAIN, LEFT_OUT, SWAPPED, SENT_BACK, CASES };

    for (int turn = 0; turn < 2 * CASES; turn++) {
        int what = turn / 2;
        bool is_host = turn % 2;
        uint8_t first[LOG_SIZE];
        uint8_t second[LOG_SIZE];

        peer_t* peer = start_signed(is_host);
        ib_bridge_signer_t again = peer->sent;
        again.count--; /* the last message that was sent */

        if (what == SENT_BACK) {
            uint64_t number = peer->sent.count;
            TEST_ASSERT_TRUE(number < LOG_COUNT);
            while (peer->received.count <= number) NEXT_PING(peer);
            TEST_ASSERT_TRUE(peer->log[number].size > 0);
            send_bytes(peer, peer->log[number].bytes, peer->log[number].size);
        } else if (what == AGAIN) {
            /* The same bytes as the last message, which was accepted. */
            send_bytes(peer, first, make_signed_values(first, &again, 10, 20));
        } else {
            size_t size = make_signed_values(first, &peer->sent, 99, NO_VALUE);
            size_t second_size = make_signed_values(second, &peer->sent, NO_VALUE, 98);

            if (what == SIGNATURE) first[size - 1] ^= 0x80;
            if (what == VALUE) first[IB_BRIDGE_WIRE_HEADER_SIZE + 1 + strlen(topic) + 4 + 5] ^= 1;
            if (what == NONE) size -= IB_BRIDGE_DIGEST_SIZE;
            if (what == SWAPPED || what == LEFT_OUT) send_bytes(peer, second, second_size);
            if (what != LEFT_OUT) send_bytes(peer, first, size);
            if (what != SWAPPED && what != LEFT_OUT) send_bytes(peer, second, second_size);
        }
        expect_signature_refused(peer, is_host, cases[what], __LINE__);
    }
}

/* LNK-58: values given again once the topic holds others: the topic keeps the new ones. */
static void test_old_values(void) {
    uint8_t old[LOG_SIZE];

    use_key();
    peer_t* peer = start_export(1000);
    size_t size = make_signed_values(old, &peer->sent, 99, 98);
    send_bytes(peer, old, size);
    WAIT_INT(host, "i", 99);
    send_values(peer, 10, 20, NULL, NO_VALUE);
    WAIT_INT(host, "n", 20);

    send_bytes(peer, old, size);
    expect_signature_refused(peer, true, "old values", __LINE__);
}

/* LNK-59: what is left to a relay. It gave each bridge the greeting of the other, so the greeting is right and the bridge
 * talks to it; but it has not the key, so what it writes itself is signed with another one, and is refused. */
static void test_relay(void) {
    for (int turn = 0; turn < 2; turn++) {
        bool is_host = turn == 1;
        uint8_t bytes[LOG_SIZE];
        ib_bridge_signer_t sent = {0};
        ib_bridge_signer_t received = {0};

        peer_t* peer = start_signed(is_host);
        make_signers(peer, OTHER_KEY, &sent, &received);
        sent.count = peer->sent.count; /* it can count */
        send_bytes(peer, bytes, make_signed_values(bytes, &sent, 99, 98));
        expect_signature_refused(peer, is_host, "a relay", __LINE__);
    }
}

/* LNK-60: without a key no message has a signature, and 32 bytes more after one break the protocol. */
static void test_no_signature_without_a_key(void) {
    uint8_t more[IB_BRIDGE_DIGEST_SIZE];

    memset(more, 0xaa, sizeof(more));
    peer_t* peer = start_export(1000);
    EXPECT_NOTHING(peer); /* the messages of the bridge follow each other, with nothing between */

    send_values(peer, 99, NO_VALUE, NULL, NO_VALUE);
    send_bytes(peer, more, sizeof(more));
    EXPECT_CLOSED(peer);
    WAIT_EVENT("disconnected: a message of an unknown type (170)", 1);
    TEST_ASSERT_EQUAL_INT64(99, read_int(host, "i"));
}

/* LNK-61: with a key, bytes that are no whole message with a right signature do not count for the age: a message made longer
 * than it is does not hide that nothing true comes any more. Once it is whole and right, the age is small again. */
static void test_signed_age(void) {
    uint8_t bytes[LOG_SIZE];

    peer_t* peer = start_signed(false);
    step_for(QUIET_MS);
    int64_t first = status_of("heard");
    TEST_ASSERT_TRUE(first != NO_VALUE);

    size_t size = make_signed_values(bytes, &peer->sent, 11, NO_VALUE);
    size_t sent = 0;
    double before = age_of(guest);
    for (int64_t end = now_ms() + 500; now_ms() < end;) {
        if (sent < size - 1) send_bytes(peer, bytes + sent++, 1);
        step_for(10);
    }
    TEST_ASSERT_TRUE(status_of("heard") == first);
    TEST_ASSERT_TRUE(age_of(guest) >= before + 0.4);
    TEST_ASSERT_EQUAL_INT64(10, read_int(guest, "i"));

    send_bytes(peer, bytes + sent, size - sent);
    WAIT_INT(guest, "i", 11);
    for (int64_t end = now_ms() + WAIT_MS; status_of("heard") == first && now_ms() < end;) step();
    TEST_ASSERT_TRUE(status_of("heard") > first);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    RUN_TEST(test_greeting);
    RUN_TEST(test_wrong_start);
    RUN_TEST(test_wrong_greetings);
    RUN_TEST(test_two_connections);
    RUN_TEST(test_twice_and_itself);
    RUN_TEST(test_reconnection);
    RUN_TEST(test_garbage);
    RUN_TEST(test_want);
    RUN_TEST(test_copy);
    RUN_TEST(test_write_on_a_copy);
    RUN_TEST(test_gone);
    RUN_TEST(test_peer_lost);
    RUN_TEST(test_connection_given_up);
    RUN_TEST(test_no_longer_wanted);
    RUN_TEST(test_not_asked_for);
    RUN_TEST(test_already_hosted);
    RUN_TEST(test_refused_definition);
    RUN_TEST(test_conflict);
    RUN_TEST(test_export);
    RUN_TEST(test_host_comes_and_goes);
    RUN_TEST(test_write_from_a_peer);
    RUN_TEST(test_writes_that_cross);
    RUN_TEST(test_refused_write);
    RUN_TEST(test_drop);
    RUN_TEST(test_a_copy_is_not_exported);
    RUN_TEST(test_cut_and_joined);
    RUN_TEST(test_slow_peer);
    RUN_TEST(test_pings);
    RUN_TEST(test_pongs);
    RUN_TEST(test_wrong_answers);
    RUN_TEST(test_age);
    RUN_TEST(test_delay);
    RUN_TEST(test_pings_of_a_slow_peer);
    RUN_TEST(test_announces);
    RUN_TEST(test_found);
    RUN_TEST(test_ignored_announcements);
    RUN_TEST(test_heard_when_linked);
    RUN_TEST(test_found_again);
    RUN_TEST(test_found_by_both);
    RUN_TEST(test_given_and_found);
    RUN_TEST(test_discovery_port_taken);
    RUN_TEST(test_discovery_off);
    RUN_TEST(test_addresses_to_announce_to);
    RUN_TEST(test_too_many_found);
    RUN_TEST(test_keys);
    RUN_TEST(test_nothing_before_the_proof);
    RUN_TEST(test_wrong_proofs);
    RUN_TEST(test_other_messages_before_the_proof);
    RUN_TEST(test_proof_not_asked_for);
    RUN_TEST(test_replay);
    RUN_TEST(test_reflection);
    RUN_TEST(test_stolen_id);
    RUN_TEST(test_given_peer_refused);
    RUN_TEST(test_found_refused);
    RUN_TEST(test_wrong_keys);
    RUN_TEST(test_signed_guest);
    RUN_TEST(test_signed_host);
    RUN_TEST(test_wrong_signatures);
    RUN_TEST(test_old_values);
    RUN_TEST(test_relay);
    RUN_TEST(test_no_signature_without_a_key);
    RUN_TEST(test_signed_age);
    return UNITY_END();
}
