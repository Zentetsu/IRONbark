/*
 * request.h — internal: the lines a node writes in the request list of the bridge, to ask for a topic of another machine.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 * Internal: not installed. Reaches SharedMemory through a topic only (docs/ARCHITECTURE.md).
 *
 * The request list is a shared memory that the bridge hosts. A node is a guest of it and writes one line per topic it
 * wants, in the dict `wanted`: the key is "<process number>.<serial>/<topic name>", the value true, or none once the
 * topic is no longer wanted. The serial is a number that each guest topic of a process takes, so that two nodes of one
 * process that want the same topic have a line each. A node writes its own lines only. The field `id` changes each time the lines may have been lost (the
 * bridge started, or cleaned the list): a line is written again when the id is not the one it was written under.
 */
#ifndef IB_SRC_REQUEST_H
#define IB_SRC_REQUEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "file/file.h"
#include "ironbark/ironbark.h"

/* ---- Defines ---- */

/** The name of the request list: no topic may have it. */
#define IB_REQUEST_LIST_NAME "ironbark_requests"
/** Its field that changes when the lines may have been lost; 0 while the bridge is starting. */
#define IB_REQUEST_FIELD_ID "id"
/** Its dict of lines. */
#define IB_REQUEST_FIELD_WANTED "wanted"
/** The size of a key with its final zero: a process number, '.', a serial, '/', a topic name. */
#define IB_REQUEST_KEY_SIZE (20 + 1 + 20 + 1 + IB_NAME_MAX_LENGTH + 1)

/* ---- Types ---- */

/** What a guest topic remembers of its line; zeroed: no line written. */
typedef struct {
    uint64_t id;          /* the id of the list when the line was written; 0: not written */
    long pid;             /* the process that wrote it */
    unsigned long serial; /* the number of this topic among the guest topics of the process; 0: none taken yet */
} ib_request_t;

/* ---- Functions ---- */

/**
 * Write the key of a line.
 * @param key Where to write it: IB_REQUEST_KEY_SIZE bytes.
 * @param pid The process number.
 * @param serial The serial of the guest topic.
 * @param name The name of the topic.
 */
void ib_request_key(char key[IB_REQUEST_KEY_SIZE], long pid, unsigned long serial, const char* name);

/**
 * Ask the bridge for a topic, unless the line of this process is in the list already. Without a bridge, nothing is
 * done. Never fails for its caller: a request that can't be written is tried again at the next call.
 * @param list The request list, as a guest topic.
 * @param name The name of the topic wanted.
 * @param request What the topic remembers of its line; updated.
 */
void ib_request_want(ib_topic_t* list, const char* name, ib_request_t* request);

/**
 * Tell the bridge that a topic is no longer wanted by this process, if its line is in the list.
 * @param list The request list, as a guest topic.
 * @param name The name of the topic.
 * @param request What the topic remembers of its line; no line is remembered after the call.
 */
void ib_request_drop(ib_topic_t* list, const char* name, ib_request_t* request);

/**
 * Tell whether a bridge runs on this machine: it hosts the list. One look, no waiting.
 */
bool ib_request_list_is_there(void);

#endif /* IB_SRC_REQUEST_H */
