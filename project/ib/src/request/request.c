/*
 * request.c — the lines a node writes in the request list of the bridge, to ask for a topic of another machine.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 */
#include "request/request.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "topic/topic.h"

/* ---- Helpers ---- */

/* Give the id of the list; 0 when there is no bridge, or when it is starting. */
static uint64_t list_id(ib_topic_t* list) {
    uint64_t id = 0;
    bool is_none = false;
    sm_err_t code = SM_ERR_NOT_FOUND;

    IB_TOPIC_SM_CALL(list, code, sm_read_uint(sm, IB_REQUEST_FIELD_ID, &id, &is_none));
    return code == SM_ERR_OK && !is_none ? id : 0;
}

/* Set the line of a guest topic of this process: true, or none. */
static sm_err_t set_line(ib_topic_t* list, const char* name, unsigned long serial, bool wanted) {
    char key[IB_REQUEST_KEY_SIZE];
    uint8_t bytes[IB_REQUEST_KEY_SIZE + 32];
    size_t used = 0;
    sm_writer_t writer;

    ib_request_key(key, (long)getpid(), serial, name);

    sm_writer_begin(&writer, bytes, sizeof(bytes), SM_TYPE_DICT, 1);
    sm_put_string(&writer, key, strlen(key));
    if (wanted)
        sm_put_bool(&writer, true);
    else
        sm_put_none(&writer);

    sm_err_t code = sm_writer_end(&writer, &used);
    if (code != SM_ERR_OK) return code;

    IB_TOPIC_SM_CALL(list, code, sm_update_dict(sm, IB_REQUEST_FIELD_WANTED, bytes, used));
    return code;
}

/* ---- Internal API ---- */

void ib_request_key(char key[IB_REQUEST_KEY_SIZE], long pid, unsigned long serial, const char* name) { snprintf(key, IB_REQUEST_KEY_SIZE, "%ld.%lu/%s", pid, serial, name); }

void ib_request_want(ib_topic_t* list, const char* name, ib_request_t* request) {
    uint64_t id = list_id(list);
    long pid = (long)getpid();

    if (id == 0) return;                                  /* no bridge: IRONBark stays local */
    if (request->id == id && request->pid == pid) return; /* the line is there */

    /* Nodes of several threads may take a serial at the same time. */
    static atomic_ulong last_serial = 0;
    if (request->serial == 0) request->serial = atomic_fetch_add(&last_serial, 1) + 1;

    if (set_line(list, name, request->serial, true) != SM_ERR_OK) return;

    request->id = id;
    request->pid = pid;
}

void ib_request_drop(ib_topic_t* list, const char* name, ib_request_t* request) {
    /* Its own line only. Whatever the id of the list now: a cleaning kept the line under a new id. In the list of a
     * bridge that restarted, which never had the line, this adds one that asks for nothing: the next cleaning takes it. */
    if (request->id != 0 && request->pid == (long)getpid() && list_id(list) != 0) set_line(list, name, request->serial, false);

    request->id = 0;
    request->pid = 0;
}

bool ib_request_list_is_there(void) {
    ib_topic_t* list = NULL;
    bool is_there = false;

    if (ib_topic_guest(IB_REQUEST_LIST_NAME, &list) != IB_OK) return false;
    ib_topic_available(list, &is_there);
    ib_topic_close(list);
    return is_there;
}
