/*
 * requests.h — the bridge's side of the request list: hosts it, and reads which topics the nodes of the machine want.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5. The lines are described in project/ib/src/request/request.h.
 * Internal: not installed.
 */
#ifndef IB_BRIDGE_REQUESTS_H
#define IB_BRIDGE_REQUESTS_H

#include <stddef.h>
#include <stdint.h>

#include "file/file.h"
#include "ironbark/ironbark.h"

/* ---- Defines ---- */

/** The bytes reserved for the lines: about a thousand of them. */
#define IB_BRIDGE_REQUESTS_SIZE 65536
/** The lines that ask for nothing (a closed or dead node) above which the list is cleaned. */
#define IB_BRIDGE_REQUESTS_STALE_MAX 32

/* ---- Types ---- */

typedef struct ib_bridge_requests ib_bridge_requests_t;

/** The topics wanted: their names, sorted, each once. */
typedef struct {
    const char (*names)[IB_NAME_MAX_LENGTH + 1];
    size_t count;
} ib_bridge_wanted_t;

/* ---- Functions ---- */

/**
 * Create the request list and host it.
 * @param requests The list; to end with ib_bridge_requests_stop. Left untouched when the function fails.
 * @return IB_ERR_ALREADY_HOSTED when a bridge runs on this machine already; IB_ERR_SHAREDMEMORY; IB_ERR_INVALID_FILE
 *         when no temporary file can be made; IB_ERR_NO_MEMORY. ib_last_error_message says why.
 */
ib_err_t ib_bridge_requests_start(ib_bridge_requests_t** requests);

/**
 * End the request list: the nodes see that there is no bridge.
 * @param requests The list; NULL is accepted.
 */
void ib_bridge_requests_stop(ib_bridge_requests_t* requests);

/**
 * Read which topics are wanted now: those with at least one line that says true and whose process is alive. A line
 * that is not one (another key, another value) asks for nothing. When too many lines ask for nothing, the list is
 * cleaned: written again with the other lines only, under a new id.
 * @param requests The list.
 * @param wanted The topics wanted; good until the next call on the list.
 * @return IB_OK; IB_ERR_SHAREDMEMORY when the list can't be read; IB_ERR_NO_MEMORY.
 */
ib_err_t ib_bridge_requests_read(ib_bridge_requests_t* requests, ib_bridge_wanted_t* wanted);

/**
 * Give the id of the list: it changes each time the list is cleaned.
 * @param requests The list.
 * @return The id; never 0.
 */
uint64_t ib_bridge_requests_id(const ib_bridge_requests_t* requests);

#endif /* IB_BRIDGE_REQUESTS_H */
