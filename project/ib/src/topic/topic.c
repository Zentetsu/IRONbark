/*
 * topic.c — one topic, hosted or guest: its SharedMemory handle, and the finding of an absent host.
 *
 * Spec: docs/spec/3 - Connection Policy.md.
 */
#include "topic/topic.h"

#include <stdlib.h>
#include <string.h>

#include "request/request.h"

struct ib_topic {
    char* name;     /* the name of the topic: the name of its shared memory */
    sm_t* sm;       /* the handle; NULL for a guest topic that is not connected */
    bool hosted;    /* true: this node created the topic; false: it is a guest of it */
    size_t borrows; /* borrows not released yet: while there is one, the handle is kept (its memory is in use) */

    ib_topic_t* requests; /* the request list of the bridge, for a guest topic of a node; not owned */
    ib_request_t request; /* what is remembered of the line of this topic in the list */

    ib_status_t* status; /* the status of the bridge, for a topic of a node; not owned */
};

/* ---- Helpers ---- */

static ib_topic_t* new_topic(const char* name, bool hosted) {
    ib_topic_t* topic = calloc(1, sizeof(*topic));
    if (!topic) return NULL;

    size_t size = strlen(name) + 1;
    topic->name = malloc(size);
    if (!topic->name) {
        free(topic);
        return NULL;
    }
    memcpy(topic->name, name, size);
    topic->hosted = hosted;
    return topic;
}

/* Tell whether a code of SharedMemory says that the handle of a guest has no host any more. */
static bool host_is_gone(sm_err_t code) {
    switch (code) {
        /* The host is not there any more, or not yet again. */
        case SM_ERR_NOT_FOUND:
        case SM_ERR_NOT_INITIALIZED:
        case SM_ERR_CLOSED:
        case SM_ERR_ABANDONED:
        case SM_ERR_RESTARTING:
        /* The host came back with other fields: this handle is ended for good, the name is opened again. */
        case SM_ERR_HASH_MISMATCH:
        /* A shared memory in error, that a new host may have replaced. */
        case SM_ERR_INVALID_STATE:
            return true;

        default:
            return false;
    }
}

/* ---- Internal API ---- */

ib_err_t ib_topic_host(const char* name, const char* definition_path, ib_topic_t** topic) {
    ib_topic_t* result = new_topic(name, true);
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The topic '%s': not enough memory", name);

    sm_err_t code = sm_create(definition_path, &result->sm);
    if (code != SM_ERR_OK) {
        ib_topic_close(result);

        if (code == SM_ERR_ALREADY_EXISTS) return ib_error_refuse(IB_ERR_ALREADY_HOSTED, "The topic '%s' is already hosted by a running node", name);
        return ib_error_refuse(ib_error_from_sm(code), "The topic '%s' can't be created: %s", name, sm_last_error_message());
    }

    *topic = result;
    return IB_OK;
}

ib_err_t ib_topic_guest(const char* name, ib_topic_t** topic) {
    ib_topic_t* result = new_topic(name, false);
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The topic '%s': not enough memory", name);

    /* One look now; whatever it sees, the topic exists: the host may come later (spec 3 §1). */
    sm_t* sm = NULL;
    ib_topic_use(result, &sm);

    *topic = result;
    return IB_OK;
}

void ib_topic_ask_through(ib_topic_t* topic, ib_topic_t* requests) {
    topic->requests = requests;

    /* The look made when the topic was opened saw no host: the bridge is asked now (spec 4 §5). */
    if (!topic->sm) ib_request_want(requests, topic->name, &topic->request);
}

void ib_topic_measure_with(ib_topic_t* topic, ib_status_t* status) { topic->status = status; }

bool ib_topic_name_is_reserved(const char* name) { return strcmp(name, IB_REQUEST_LIST_NAME) == 0 || strcmp(name, IB_STATUS_NAME) == 0; }

void ib_topic_close(ib_topic_t* topic) {
    if (!topic) return;

    if (topic->requests) ib_request_drop(topic->requests, topic->name, &topic->request);

    sm_close(topic->sm);
    free(topic->name);
    free(topic);
}

const char* ib_topic_name(const ib_topic_t* topic) { return topic->name; }

sm_err_t ib_topic_use(ib_topic_t* topic, sm_t** sm) {
    *sm = NULL;

    if (!topic->sm) {
        /* One look, no waiting (spec 3 §2). IRONBark looks again by itself at the next call: SharedMemory is not asked to
         * follow a producer that closed or died. */
        sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
        options.wait_timeout_ms = 0;
        options.follow_restarts = false;

        sm_err_t code = sm_open_name(topic->name, &options, &topic->sm);
        if (code != SM_ERR_OK) {
            topic->sm = NULL;

            /* The host is not on this machine: the bridge is asked for it, unless it was asked already. */
            if (topic->requests) ib_request_want(topic->requests, topic->name, &topic->request);
            return code;
        }
    }

    *sm = topic->sm;
    return SM_ERR_OK;
}

bool ib_topic_lost(ib_topic_t* topic, sm_err_t code) {
    if (topic->hosted || !topic->sm || code == SM_ERR_OK) return false;

    /* A borrowed view points into the memory of the handle: it is kept until the view is released. */
    if (topic->borrows > 0) return false;

    /* Another refusal (an unknown field, for example) may come from a handle whose host is gone: SharedMemory looks at
     * the field before it looks at the host. One look at the host tells. */
    if (!host_is_gone(code) && !host_is_gone(sm_ping(topic->sm))) return false;

    sm_close(topic->sm);
    topic->sm = NULL;
    return true;
}

void ib_topic_borrowed(ib_topic_t* topic) { topic->borrows++; }

void ib_topic_released(ib_topic_t* topic) {
    if (topic->borrows > 0) topic->borrows--;
}

/* ---- Public ---- */

ib_err_t ib_topic_available(ib_topic_t* topic, bool* available) {
    if (!topic || !available) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_ERR_HOST_ABSENT;
    IB_TOPIC_CALL(topic, err, sm_ping(sm));

    *available = err == IB_OK;
    return IB_OK;
}

ib_err_t ib_topic_age(ib_topic_t* topic, double* seconds) {
    if (!topic || !seconds) return IB_ERR_INVALID_ARGUMENT;

    /* A topic of this node is on this machine: there is nothing to look at. */
    *seconds = topic->hosted || !topic->status ? 0 : ib_status_age(topic->status, topic->name);
    return IB_OK;
}

ib_err_t ib_topic_delay(ib_topic_t* topic, double* seconds) {
    if (!topic || !seconds) return IB_ERR_INVALID_ARGUMENT;

    *seconds = topic->status ? ib_status_delay(topic->status, topic->name) : 0;
    return IB_OK;
}
