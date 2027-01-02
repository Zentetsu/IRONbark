/*
 * status.c — the numbers the bridge publishes about the topics it copies and sends, read by the nodes.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §9.
 */
#include "status/status.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "topic/topic.h"

/* ---- Helpers ---- */

/* Find the number of a topic in a dict of the status. */
static bool find(const uint8_t* bytes, size_t size, const char* name, int64_t* number) {
    sm_cursor_t cursor;
    uint32_t pairs = 0;
    size_t length = strlen(name);
    bool is_it = false;

    if (sm_cursor_begin(&cursor, bytes, size, SM_TYPE_DICT, &pairs) != SM_ERR_OK) return false;

    for (;;) {
        sm_element_t element;
        bool done = false;

        if (sm_cursor_next(&cursor, &element, &done) != SM_ERR_OK || done) return false;
        if (element.depth != 1) continue;

        if (element.is_key) {
            is_it = element.tag == SM_TYPE_STRING && element.size == length && memcmp(element.bytes, name, length) == 0;
        } else if (is_it) {
            if (element.tag != SM_TYPE_INT || element.numeric != SM_DTYPE_INT64) return false;
            *number = element.value.i;
            return true;
        }
    }
}

/* Read the number of a topic in a dict of the status; false when there is none, whatever the reason. */
static bool read_number(ib_status_t* status, const char* field, const char* name, int64_t* number) {
    size_t used = 0;
    bool is_none = false;
    sm_err_t code = SM_ERR_NOT_FOUND;

    /* Made at the first look: a program that asks for no number pays nothing. */
    if (!status->bytes) status->bytes = malloc(IB_STATUS_DICT_SIZE);
    if (!status->bytes) return false;
    if (!status->topic && ib_topic_guest(IB_STATUS_NAME, &status->topic) != IB_OK) return false;

    IB_TOPIC_SM_CALL(status->topic, code, sm_read_dict(sm, field, status->bytes, IB_STATUS_DICT_SIZE, &used, &is_none));
    return code == SM_ERR_OK && !is_none && find(status->bytes, used, name, number);
}

/* ---- Internal API ---- */

int64_t ib_status_now(void) {
    struct timespec now = {0};

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

double ib_status_age(ib_status_t* status, const char* name) {
    int64_t heard = 0;

    if (!read_number(status, IB_STATUS_FIELD_HEARD, name, &heard)) return 0;

    /* The clock is read after the status: what it says is never in the future. */
    int64_t now = ib_status_now();
    return now > heard ? (double)(now - heard) / 1e9 : 0;
}

double ib_status_delay(ib_status_t* status, const char* name) {
    int64_t delay = 0;

    return read_number(status, IB_STATUS_FIELD_DELAY, name, &delay) && delay > 0 ? (double)delay / 1e9 : 0;
}

void ib_status_close(ib_status_t* status) {
    ib_topic_close(status->topic);
    free(status->bytes);
    *status = (ib_status_t){0};
}
