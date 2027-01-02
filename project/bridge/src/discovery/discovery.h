/*
 * discovery.h — how bridges find each other: the announcement that each one sends again and again by UDP broadcast, and
 * those of the others.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §4.
 * Internal: not installed. Connects to nobody: the module link decides what to do with a bridge that is heard.
 *
 * No call waits, but ib_bridge_discovery_new when it is given the name of a machine.
 */
#ifndef IB_BRIDGE_DISCOVERY_H
#define IB_BRIDGE_DISCOVERY_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"
#include "wire/wire.h"

/* ---- Defines ---- */

/** The UDP port of the announcements: the same number as the TCP port of a bridge. */
#define IB_BRIDGE_DISCOVERY_PORT 47800
/** How often a bridge announces itself, in milliseconds. */
#define IB_BRIDGE_ANNOUNCE_PERIOD_MS 1000
/** The most addresses that announcements are broadcast to. */
#define IB_BRIDGE_BROADCASTS_MAX 32

/* ---- Types ---- */

typedef struct ib_bridge_discovery ib_bridge_discovery_t;

/** A bridge that was heard. */
typedef struct {
    uint64_t id;                /* 0: what came is to be ignored */
    struct sockaddr_in address; /* where it can be connected to: the address it sent from, the port it announced */
} ib_bridge_heard_t;

/* ---- Functions ---- */

/**
 * Prepare the discovery. Nothing is sent and nothing is heard before ib_bridge_discovery_open.
 * @param announce_to Where the announcements go in place of the broadcast addresses, each "<host>[:<port>]".
 * @param count How many; 0: the broadcast addresses.
 * @param period_ms How often to announce; 0: IB_BRIDGE_ANNOUNCE_PERIOD_MS.
 * @param discovery The discovery; to end with ib_bridge_discovery_free. Left untouched when the function fails.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT for a wrong address; IB_ERR_NO_MEMORY.
 */
ib_err_t ib_bridge_discovery_new(const char* const* announce_to, size_t count, int period_ms, ib_bridge_discovery_t** discovery);

/** End a discovery. NULL is accepted. */
void ib_bridge_discovery_free(ib_bridge_discovery_t* discovery);

/**
 * Take the UDP port. The first announcement is then due at once.
 * @param port The port; 0 for any free one. Broadcasts are sent to the same port.
 * @param own What this bridge announces.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT when the port can't be had: ib_last_error_message says why.
 */
ib_err_t ib_bridge_discovery_open(ib_bridge_discovery_t* discovery, uint16_t port, const ib_bridge_announcement_t* own);

/** The UDP port. */
uint16_t ib_bridge_discovery_real_port(const ib_bridge_discovery_t* discovery);

/** The socket, to wait for. */
int ib_bridge_discovery_socket(const ib_bridge_discovery_t* discovery);

/** When the next announcement is due, in milliseconds. */
int64_t ib_bridge_discovery_due_at(const ib_bridge_discovery_t* discovery);

/**
 * How long a bridge may be silent before its place is given to another, in milliseconds: several announcements. They are
 * datagrams, and one may be lost.
 */
int64_t ib_bridge_discovery_silence(const ib_bridge_discovery_t* discovery);

/** Announce this bridge, if it is due. What can't be sent is not: there may be a network the next time. */
void ib_bridge_discovery_announce(ib_bridge_discovery_t* discovery, int64_t now);

/**
 * Take one datagram that came.
 * @param heard The bridge that sent it; its id is 0 when the datagram is to be ignored: no announcement, another version,
 *              another group, or this bridge itself.
 * @return false when none waits.
 */
bool ib_bridge_discovery_hear(ib_bridge_discovery_t* discovery, ib_bridge_heard_t* heard);

/**
 * Find where to broadcast: 255.255.255.255, then the broadcast address of each IPv4 interface that is up and has one. A
 * system sends the first one through one interface only.
 * @param addresses Where they go.
 * @param most How many there is room for, at least 1.
 * @return How many were found.
 */
size_t ib_bridge_discovery_broadcasts(struct in_addr* addresses, size_t most);

#endif /* IB_BRIDGE_DISCOVERY_H */
