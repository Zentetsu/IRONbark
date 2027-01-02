/*
 * exports.h — the side of the host: the topics that other bridges want from this machine, and what is sent of them.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5 to §8.
 * Internal: not installed.
 *
 * As in imports.h, a function that receives a message returns IB_ERR_INVALID_ARGUMENT when it breaks the protocol.
 */
#ifndef IB_BRIDGE_EXPORTS_H
#define IB_BRIDGE_EXPORTS_H

#include <stdbool.h>

#include "connection/connection.h"
#include "event/event.h"
#include "imports/imports.h"
#include "ironbark/ironbark.h"
#include "measures/measures.h"

/* ---- Defines ---- */

/** The most topics one peer may want at a time: above, it breaks the protocol. A request list holds fewer names. */
#define IB_BRIDGE_EXPORTS_PER_PEER_MAX 4096

/* ---- Types ---- */

typedef struct ib_bridge_exports ib_bridge_exports_t;

/* ---- Functions ---- */

/**
 * Start with no topic.
 * @param reporter Where the events go; kept, not copied.
 * @param imports To never export a copy; kept.
 * @return NULL when there is not enough memory.
 */
ib_bridge_exports_t* ib_bridge_exports_new(const ib_bridge_reporter_t* reporter, const ib_bridge_imports_t* imports);

/** Close every source and end. NULL is accepted. */
void ib_bridge_exports_free(ib_bridge_exports_t* exports);

/** A WANT came: remembered until a DROP or the loss of the peer, whether the topic has a host now or not. */
ib_err_t ib_bridge_exports_want(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const char* name);

/** A DROP came. */
void ib_bridge_exports_drop(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const char* name);

/** VALUES came, that are not for a copy: what the guests of the peer wrote goes into the topic. */
ib_err_t ib_bridge_exports_values(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message);

/** A peer is lost: everything it wanted is forgotten. */
void ib_bridge_exports_remove_peer(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer);

/** One round: a look for the hosts that are not there yet; the changes of the others are sent. */
void ib_bridge_exports_round(ib_bridge_exports_t* exports);

/** Tell whether a round has nothing to do. */
bool ib_bridge_exports_is_empty(const ib_bridge_exports_t* exports);

/**
 * Give, for each topic sent, the longest time its values take to reach each peer, once a round trip is known: the time a
 * value may wait before a round reads it, and half the round trip.
 *
 * @param wait How long a value may wait for a round, in nanoseconds.
 */
void ib_bridge_exports_measure(const ib_bridge_exports_t* exports, ib_bridge_measures_t* measures, int64_t wait);

#endif /* IB_BRIDGE_EXPORTS_H */
