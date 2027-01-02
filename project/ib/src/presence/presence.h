/*
 * presence.h — internal: how the bridge of a machine knows that a node is left on it.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Internal: not installed. Knows neither the nodes nor SharedMemory (docs/ARCHITECTURE.md).
 *
 * Each node holds a shared lock (flock) on one file of the user for its whole life, whether a bridge runs or not. The
 * bridge asks for the exclusive lock, which it gets only when no node is there, and gives it back at once. The system
 * releases the lock of a process that ends in any way: a node that was killed is not there any more.
 *
 * The file is where SharedMemory has its own lock files, /dev/shm on Linux and /tmp on macOS, one per user: a place that
 * is there whenever a topic can be.
 */
#ifndef IB_SRC_PRESENCE_H
#define IB_SRC_PRESENCE_H

#include <stdbool.h>

#include "ironbark/error.h"

/* ---- Defines ---- */

/** The environment variable that gives another file. For the tests: their nodes and their bridges are apart from those of
 * the user. */
#define IB_PRESENCE_VARIABLE "IB_NODES_LOCK"

/* ---- Functions ---- */

/**
 * Say that a node is there, until ib_presence_end. Each node has its own lock, also two nodes of one process.
 * @param lock The lock; -1 when the function fails.
 * @return IB_OK; IB_ERR_INVALID_FILE when the file can't be made or locked. ib_last_error_message says why.
 */
ib_err_t ib_presence_begin(int* lock);

/**
 * Say that a node is not there any more.
 * @param lock The lock; -1: nothing is done.
 */
void ib_presence_end(int lock);

/**
 * Tell whether no node of the user is there.
 * @return false when one is, and when it can't be told.
 */
bool ib_presence_is_empty(void);

#endif /* IB_SRC_PRESENCE_H */
