/*
 * topic.h — internal: one topic, hosted or guest: its SharedMemory handle, and the finding of an absent host.
 *
 * Spec: docs/spec/3 - Connection Policy.md.
 * Internal: not installed. Knows no node file (docs/ARCHITECTURE.md).
 *
 * A guest topic is in one of two states. Not connected: it holds its name only; a call looks once for the host, without
 * waiting. Connected: it holds a handle; when SharedMemory answers that the host is gone, the handle is dropped and the
 * call looks once more at once, in case a new host is already there. A hosted topic is always connected.
 */
#ifndef IB_SRC_TOPIC_H
#define IB_SRC_TOPIC_H

#include "error/error.h"
#include "ironbark/ironbark.h"
#include "status/status.h"

/* ---- Functions ---- */

/**
 * Create a topic and host it.
 * @param name The name of the topic, already checked: the name its definition has.
 * @param definition_path The path of the file of its definition: a SharedMemory schema.
 * @param topic The topic; to end with ib_topic_close. Left untouched when the function fails.
 * @return IB_ERR_ALREADY_HOSTED when a running host has the topic; IB_ERR_SHAREDMEMORY for a definition that
 *         SharedMemory refuses; IB_ERR_NO_MEMORY. ib_last_error_message says why.
 */
ib_err_t ib_topic_host(const char* name, const char* definition_path, ib_topic_t** topic);

/**
 * Open a topic as a guest. The host is looked for once; the function succeeds whether it is there or not.
 * @param name The name of the topic, already checked.
 * @param topic The topic; to end with ib_topic_close. Left untouched when the function fails.
 * @return IB_OK; IB_ERR_NO_MEMORY.
 */
ib_err_t ib_topic_guest(const char* name, ib_topic_t** topic);

/**
 * Give a guest topic the request list of the bridge: each time a look finds no host on this machine, the bridge is
 * asked for the topic, unless it was asked already (spec 4 §5). If the topic is not connected, it is asked now.
 * @param topic The guest topic.
 * @param requests The request list, as a guest topic; it must outlive the topic.
 */
void ib_topic_ask_through(ib_topic_t* topic, ib_topic_t* requests);

/**
 * Give a topic the status of the bridge, from which ib_topic_age and ib_topic_delay read (spec 4 §9). Without it, they
 * give 0.
 * @param topic The topic, hosted or guest.
 * @param status The status; it must outlive the topic.
 */
void ib_topic_measure_with(ib_topic_t* topic, ib_status_t* status);

/**
 * Tell whether a name is one of the shared memories of the bridge, the request list and the status: no topic may have it.
 * @param name The name.
 */
bool ib_topic_name_is_reserved(const char* name);

/**
 * End a topic. A hosted topic stops: its guests see that the host is not there. The line of a guest topic in the
 * request list is removed.
 * @param topic The topic; NULL is accepted.
 */
void ib_topic_close(ib_topic_t* topic);

/**
 * Give the name of a topic.
 * @param topic The topic.
 * @return The name; good until ib_topic_close.
 */
const char* ib_topic_name(const ib_topic_t* topic);

/**
 * Give the handle to use now. A guest topic that is not connected looks once for its host.
 * @param topic The topic.
 * @param sm The handle; NULL when the function fails.
 * @return SM_ERR_OK; otherwise what the look saw, SM_ERR_NOT_FOUND for example.
 */
sm_err_t ib_topic_use(ib_topic_t* topic, sm_t** sm);

/**
 * Tell a topic what SharedMemory answered to a call made with its handle. When the answer says that the host of a guest
 * topic is gone, the handle is dropped and the topic is not connected any more.
 * @param topic The topic.
 * @param code The code of SharedMemory.
 * @return true when the handle was dropped: the caller looks for the host once more.
 */
bool ib_topic_lost(ib_topic_t* topic, sm_err_t code);

/**
 * Count a borrow made with the handle of a topic: until it is released, the handle is kept, even if its host is gone.
 * @param topic The topic.
 */
void ib_topic_borrowed(ib_topic_t* topic);

/**
 * Count a borrow as released.
 * @param topic The topic.
 */
void ib_topic_released(ib_topic_t* topic);

/* ---- A call to SharedMemory through a topic ---- */

/**
 * Make a call to SharedMemory with the handle of a topic, and give the code of SharedMemory for it. `call` uses the
 * variable `sm`. When the host of a guest topic turns out to be gone, the call is made once more on the host that is
 * there now, if there is one. The last error of the thread is left alone: for a call on a shared memory of the bridge,
 * made inside another call, whose error the program reads.
 */
#define IB_TOPIC_SM_CALL(topic, code, call)             \
    do {                                                \
        for (int ib_try_ = 0; ib_try_ < 2; ib_try_++) { \
            sm_t* sm = NULL;                            \
            (code) = ib_topic_use((topic), &sm);        \
            if ((code) != SM_ERR_OK) break;             \
            (code) = (call);                            \
            if (!ib_topic_lost((topic), (code))) break; \
        }                                               \
    } while (0)

/** The same, that gives the code of IRONBark and keeps the one of SharedMemory (ib_last_sm_error). */
#define IB_TOPIC_CALL(topic, result, call)       \
    do {                                         \
        sm_err_t ib_code_ = SM_ERR_NOT_FOUND;    \
        IB_TOPIC_SM_CALL(topic, ib_code_, call); \
        (result) = ib_error_from_sm(ib_code_);   \
    } while (0)

#endif /* IB_SRC_TOPIC_H */
