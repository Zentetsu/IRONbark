/*
 * imports.h — the side of the guests: the topics the nodes of this machine want, asked to the other bridges, and the
 * copies made of them.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5 to §8.
 * Internal: not installed.
 *
 * Peers are connections that are ready; the module link says when one comes and when one is lost. The functions that
 * receive a message return IB_ERR_INVALID_ARGUMENT when it breaks the protocol: the connection is to close, and
 * ib_last_error_message says why. Everything else that goes wrong concerns one topic and is an event.
 */
#ifndef IB_BRIDGE_IMPORTS_H
#define IB_BRIDGE_IMPORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "connection/connection.h"
#include "event/event.h"
#include "ironbark/ironbark.h"
#include "measures/measures.h"
#include "requests/requests.h"

/* ---- Defines ---- */

/** After values that could not be written in a copy, how long before the topic is asked again. */
#define IB_BRIDGE_IMPORTS_AGAIN_MS 1000

/* ---- Types ---- */

typedef struct ib_bridge_imports ib_bridge_imports_t;

/* ---- Functions ---- */

/**
 * Start with no topic and no peer.
 * @param reporter Where the events go; kept, not copied.
 * @return NULL when there is not enough memory.
 */
ib_bridge_imports_t* ib_bridge_imports_new(const ib_bridge_reporter_t* reporter);

/** Stop every copy and end. NULL is accepted. */
void ib_bridge_imports_free(ib_bridge_imports_t* imports);

/**
 * Take the topics wanted now: a new one is asked to every peer; for one that is no longer wanted, the peers are told and
 * its copy stops.
 * @param wanted The names, sorted, each once.
 */
void ib_bridge_imports_want(ib_bridge_imports_t* imports, const ib_bridge_wanted_t* wanted);

/** A peer is ready: every topic wanted is asked to it. */
void ib_bridge_imports_add_peer(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer);

/** A peer is lost: its copies stop, and it is forgotten. */
void ib_bridge_imports_remove_peer(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer);

/** A DEFINITION came: make the copy, unless a host of this machine or another peer has the topic. */
ib_err_t ib_bridge_imports_definition(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message);

/**
 * VALUES came: write them in the copy.
 * @param taken false when they are not for a copy: the peer hosts no such topic. They are then a write of its guests on
 *              a topic of this machine (exports.h).
 */
ib_err_t ib_bridge_imports_values(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message, int64_t now, bool* taken);

/** A GONE came: stop the copy, and wait for the next DEFINITION. */
ib_err_t ib_bridge_imports_gone(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message);

/** A WANT came: this peer does not host the topic, whatever it said before (unless it is being copied from there). */
void ib_bridge_imports_peer_wants(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const char* name);

/** One round: what the guests wrote on each copy goes to the peer it came from. */
void ib_bridge_imports_round(ib_bridge_imports_t* imports, int64_t now);

/** Tell whether a round has nothing to do. */
bool ib_bridge_imports_is_empty(const ib_bridge_imports_t* imports);

/** Tell whether this bridge hosts a copy of a topic. */
bool ib_bridge_imports_has_copy(const ib_bridge_imports_t* imports, const char* name);

/**
 * Give, for each copy, when the peer it comes from was last heard and, once a round trip is known, the longest time the
 * values take between the two bridges: the time a value may wait before a round reads it, and half the round trip. The
 * two bridges read at the same period and measure the same round trip: the guest is told what the host is told.
 *
 * @param wait How long a value may wait for a round, in nanoseconds.
 */
void ib_bridge_imports_measure(const ib_bridge_imports_t* imports, ib_bridge_measures_t* measures, int64_t wait);

#endif /* IB_BRIDGE_IMPORTS_H */
