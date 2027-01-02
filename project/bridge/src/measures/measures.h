/*
 * measures.h — the bridge's side of the status: hosts it, and publishes what was measured about each topic.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §9. The fields are described in project/ib/src/status/status.h.
 * Internal: not installed.
 *
 * At each round, the numbers are given one topic at a time (_heard, _delay), then published together. What goes wrong is
 * never an error: the numbers are a service to the nodes, and the bridge goes on without them.
 */
#ifndef IB_BRIDGE_MEASURES_H
#define IB_BRIDGE_MEASURES_H

#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"
#include "status/status.h"

/* ---- Types ---- */

typedef struct ib_bridge_measures ib_bridge_measures_t;

/* ---- Functions ---- */

/**
 * Create the status and host it, without a topic.
 * @param measures The measures; to end with ib_bridge_measures_stop. Left untouched when the function fails.
 * @return As ib_bridge_definition_create; IB_ERR_NO_MEMORY. ib_last_error_message says why.
 */
ib_err_t ib_bridge_measures_start(ib_bridge_measures_t** measures);

/** End the status: the nodes see that there is no bridge. NULL is accepted. */
void ib_bridge_measures_stop(ib_bridge_measures_t* measures);

/**
 * Give when the machine a copy comes from was last heard, for the next ib_bridge_measures_publish.
 * @param name The name of the topic.
 * @param heard_at The time, of ib_status_now.
 */
void ib_bridge_measures_heard(ib_bridge_measures_t* measures, const char* name, int64_t heard_at);

/**
 * Give how long the values of a topic take to reach one peer, for the next ib_bridge_measures_publish. Of a topic given
 * several times, the longest is published.
 * @param name The name of the topic.
 * @param delay The time, in nanoseconds.
 */
void ib_bridge_measures_delay(ib_bridge_measures_t* measures, const char* name, int64_t delay);

/**
 * Write the numbers given since the last call, and nothing else: a topic that was not given is no longer in the status.
 * Nothing is written when nothing changed. Above IB_STATUS_TOPICS_MAX topics in a dict, the last ones by name are left
 * out. A write that is refused is tried again at the next call.
 */
void ib_bridge_measures_publish(ib_bridge_measures_t* measures);

#endif /* IB_BRIDGE_MEASURES_H */
