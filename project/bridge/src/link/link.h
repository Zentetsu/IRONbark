/*
 * link.h — the bridge itself: links this machine to other bridges, and does its work one round at a time.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §3 to §8.
 * Internal: not installed.
 *
 * One thread, the one that calls ib_bridge_step; none is started.
 */
#ifndef IB_BRIDGE_LINK_H
#define IB_BRIDGE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "discovery/discovery.h"
#include "event/event.h"
#include "ironbark/ironbark.h"
#include "machine/machine.h"
#include "proof/proof.h"

/* ---- Defines ---- */

/** The port of a bridge, when the user gives none. */
#define IB_BRIDGE_DEFAULT_PORT IB_MACHINE_DEFAULT_PORT

/* The three periods (docs/DECISIONS.md D-44). */

/** How often the request list is read, in milliseconds. */
#define IB_BRIDGE_REQUESTS_PERIOD_MS 100
/** How often the sources and the copies are read, in milliseconds. */
#define IB_BRIDGE_TOPICS_PERIOD_MS 10
/** How often a PING is sent to each peer, in milliseconds. */
#define IB_BRIDGE_PING_PERIOD_MS 100

/** How long after a failure a peer is tried again, in milliseconds. */
#define IB_BRIDGE_RETRY_MS 1000
/** The same when the system does not know the name of its machine: asking for a name may stop the bridge for seconds. */
#define IB_BRIDGE_RETRY_NAME_MS 10000
/** How long a connection may take until the two bridges talk, in milliseconds. */
#define IB_BRIDGE_GREETING_MS 5000
/** The most connections at a time. */
#define IB_BRIDGE_CONNECTIONS_MAX 64
/** The most bridges refused for their key to remember: each is told once. */
#define IB_BRIDGE_REFUSED_MAX 64
/** The most bridges that were heard to remember at a time. */
#define IB_BRIDGE_FOUND_MAX 64

/* ---- Types ---- */

typedef struct ib_bridge ib_bridge_t;

typedef struct {
    const char* group;
    uint16_t port;            /* to listen on; 0: any free one */
    const char* const* peers; /* the bridges to connect to, each "<host>[:<port>]" */
    size_t peer_count;

    /* The secret key of the group: only the bridges that have the same are talked to. */
    const uint8_t* key; /* NULL: none */
    size_t key_size;    /* 1 to IB_BRIDGE_KEY_MAX; 0 without a key */

    /* How the bridges find each other. */
    bool discovery;                 /* announce this bridge, and connect to those of its group that are heard */
    uint16_t discovery_port;        /* the UDP port; 0: any free one. A program gives IB_BRIDGE_DISCOVERY_PORT */
    int announce_period_ms;         /* 0: IB_BRIDGE_ANNOUNCE_PERIOD_MS */
    const char* const* announce_to; /* in place of the broadcast addresses, each "<host>[:<port>]" */
    size_t announce_to_count;       /* 0: the broadcast addresses */

    ib_bridge_on_event_t on_event; /* NULL: events are not given */
    void* user_data;               /* given to on_event */
} ib_bridge_options_t;

/* ---- Functions ---- */

/**
 * Host the request list and the status of this machine and listen. The peers are connected to by ib_bridge_step.
 * @param options The options; nothing of them is kept but user_data. The key is copied, and the copy is wiped when the
 *                bridge stops.
 * @param bridge The bridge; to end with ib_bridge_stop. Left untouched when the function fails.
 * @return IB_ERR_INVALID_NAME for a wrong name of group; IB_ERR_INVALID_ARGUMENT for a wrong peer, a wrong
 *         size of key, a key while the system gives no random numbers, a wrong address to announce to, or a port that
 *         can't be listened on (a UDP port that can't be had is an event); IB_ERR_ALREADY_HOSTED when a bridge runs on
 *         this machine already; what ib_bridge_requests_start gives; IB_ERR_NO_MEMORY. ib_last_error_message says why.
 */
ib_err_t ib_bridge_start(const ib_bridge_options_t* options, ib_bridge_t** bridge);

/**
 * End a bridge: its copies, its connections, its status and its request list. No event is given.
 * @param bridge NULL is accepted.
 */
void ib_bridge_stop(ib_bridge_t* bridge);

/** The port the bridge listens on. */
uint16_t ib_bridge_port(const ib_bridge_t* bridge);

/** The UDP port of the announcements; 0 when there is no discovery. */
uint16_t ib_bridge_discovery_port(const ib_bridge_t* bridge);

/**
 * Do one round of work: wait until something comes from a peer or until something is to be done, then do it. What goes
 * wrong with one topic or with one peer is an event, and not an error.
 * @param bridge The bridge.
 * @param timeout_ms The longest wait.
 * @return IB_OK; an error when the bridge can't go on: its request list can't be read, or there is not enough memory.
 */
ib_err_t ib_bridge_step(ib_bridge_t* bridge, int timeout_ms);

#endif /* IB_BRIDGE_LINK_H */
