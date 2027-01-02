/*
 * starter.h — internal: starts the bridge of the machine with a node, when the machine has a file that says its group.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Internal: not installed. No network here: it starts a program, and waits for nothing but its start.
 */
#ifndef IB_SRC_STARTER_H
#define IB_SRC_STARTER_H

#include <stdbool.h>

/* ---- Defines ---- */

/** The name of the program, looked for through PATH when the environment says nothing. */
#define IB_STARTER_PROGRAM "ib_bridge"
/** The environment variable that gives the path of the program; set and empty: no bridge is ever started. */
#define IB_STARTER_VARIABLE "IB_BRIDGE_PATH"

/* ---- Functions ---- */

/**
 * Start the bridge, if the file of the machine is there and no bridge runs. Called once a node holds its lock (presence.h):
 * a bridge that is about to stop either sees the node, or is seen as gone.
 * What goes wrong is told by one warning per process, on the errors, and never to the caller: without a bridge a node
 * works with the topics of its machine.
 * @param is_seen Whether the node has its lock; if not, ib_last_error_message says why, and that is told.
 */
void ib_starter_start(bool is_seen);

#endif /* IB_SRC_STARTER_H */
