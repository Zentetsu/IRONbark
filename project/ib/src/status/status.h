/*
 * status.h — internal: the numbers the bridge publishes about the topics it copies and sends, read by the nodes.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §9.
 * Internal: not installed. Reaches SharedMemory through a topic only (docs/ARCHITECTURE.md).
 *
 * The status is a small shared memory that the bridge hosts beside the request list, and that only the bridge writes. Two
 * dicts, the key being the name of a topic, the value an int of 64 bits:
 *
 *     heard   the copies of this machine: when the bridge last heard from the machine of the host, in nanoseconds, on the
 *             clock of ib_status_now
 *     delay   the topics of this machine that are sent to others, and its copies: the longest time their values take
 *             between the two machines (to the slowest one, of several), in nanoseconds
 *
 * A topic that is in neither has no number: 0.
 */
#ifndef IB_SRC_STATUS_H
#define IB_SRC_STATUS_H

#include <stddef.h>
#include <stdint.h>

#include "file/file.h"
#include "ironbark/ironbark.h"

/* ---- Defines ---- */

/** The name of the status: no topic may have it. */
#define IB_STATUS_NAME "ironbark_status"
/** Its dict of the copies. */
#define IB_STATUS_FIELD_HEARD "heard"
/** Its dict of the topics sent. */
#define IB_STATUS_FIELD_DELAY "delay"
/** The most topics in each dict. */
#define IB_STATUS_TOPICS_MAX 2048
/** The size reserved for each dict: its number of pairs, then per pair the name (5 bytes and its characters) and the
 * number (10 bytes). */
#define IB_STATUS_DICT_SIZE (4 + IB_STATUS_TOPICS_MAX * (5 + IB_NAME_MAX_LENGTH + 10))

/* ---- Types ---- */

/** The status, for the topics of one node; zeroed: never looked at. */
typedef struct {
    ib_topic_t* topic; /* the status as a guest topic; NULL until the first look */
    uint8_t* bytes;    /* a dict as read: IB_STATUS_DICT_SIZE bytes; NULL until the first look */
} ib_status_t;

/* ---- Functions ---- */

/**
 * Give the time in nanoseconds, from a clock that nobody sets and that is the same for every process of the machine: the
 * bridge writes a time, a node compares it with its own.
 */
int64_t ib_status_now(void);

/**
 * Give the time since the bridge last heard from the machine a copy comes from.
 * @param status The status.
 * @param name The name of the topic.
 * @return The time in seconds; 0 when the topic is no copy, without a bridge, or when the status can't be read.
 */
double ib_status_age(ib_status_t* status, const char* name);

/**
 * Give how long the values of a topic take to reach its slowest remote guest.
 * @param status The status.
 * @param name The name of the topic.
 * @return The time in seconds; 0 when the topic is sent to nobody, without a bridge, or when the status can't be read.
 */
double ib_status_delay(ib_status_t* status, const char* name);

/** End the use of the status. It is as never looked at after the call. */
void ib_status_close(ib_status_t* status);

#endif /* IB_SRC_STATUS_H */
