/*
 * requests.c — the bridge's side of the request list: hosts it, and reads which topics the nodes of the machine want.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 */
#include "requests/requests.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "definition/definition.h"
#include "error/error.h"
#include "request/request.h"

struct ib_bridge_requests {
    sm_t* sm;
    uint64_t id;

    uint8_t* bytes;   /* the dict as read: IB_BRIDGE_REQUESTS_SIZE bytes */
    uint8_t* cleaned; /* the dict as written again by a cleaning: as many */

    char (*names)[IB_NAME_MAX_LENGTH + 1]; /* the topics wanted */
    size_t name_count;
    size_t name_capacity;

    char (*keys)[IB_REQUEST_KEY_SIZE]; /* the lines that ask for a topic: what a cleaning keeps */
    size_t key_count;
    size_t key_capacity;
};

/* ---- Helpers ---- */

/* The definition of the list. Its id is 0 until the bridge has written the real one. */
static const char DEFINITION[] = "{ \"version\": 2, \"name\": \"" IB_REQUEST_LIST_NAME
                                 "\", \"fields\": ["
                                 "{ \"name\": \"" IB_REQUEST_FIELD_ID
                                 "\", \"type\": \"int\", \"width\": 64, \"signed\": false, \"default\": 0 },"
                                 "{ \"name\": \"" IB_REQUEST_FIELD_WANTED "\", \"type\": \"dict\", \"max_size\": %d, \"default\": {} } ] }";

/* Create the shared memory of the list. */
static ib_err_t create_list(sm_t** sm) {
    char definition[sizeof(DEFINITION) + 16];
    int length = snprintf(definition, sizeof(definition), DEFINITION, IB_BRIDGE_REQUESTS_SIZE);

    ib_err_t err = ib_bridge_definition_create(definition, (size_t)length, sm);
    if (err == IB_ERR_ALREADY_HOSTED) return ib_error_refuse(err, "A bridge is already running on this machine");

    return err;
}

/* An id that no list of this machine had before: the time, in nanoseconds. Never 0. */
static uint64_t new_id(void) {
    struct timespec now = {0};
    clock_gettime(CLOCK_REALTIME, &now);

    uint64_t id = (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
    return id ? id : 1;
}

/* Make room for one more element of an array. */
static bool make_room(void** array, size_t count, size_t* capacity, size_t element_size) {
    if (count < *capacity) return true;

    size_t wider = *capacity ? *capacity * 2 : 16;
    void* moved = realloc(*array, wider * element_size);
    if (!moved) return false;

    *array = moved;
    *capacity = wider;
    return true;
}

/* Tell whether a process is there: also one that this user may not signal. */
static bool is_alive(long pid) { return kill((pid_t)pid, 0) == 0 || errno == EPERM; }

/*
 * Read a key: "<process number>.<serial>/<topic name>".
 * @return The name of the topic, inside `key`; NULL when the key is not one of a line.
 */
static const char* parse_key(const char* key, long* pid) {
    char* end = NULL;

    if (key[0] < '1' || key[0] > '9') return NULL;

    errno = 0;
    long number = strtol(key, &end, 10);
    if (errno != 0 || number <= 0 || number > INT_MAX || *end != '.') return NULL;

    /* The serial: digits only; its value tells the bridge nothing. */
    const char* serial = end + 1;
    size_t digits = strspn(serial, "0123456789");
    if (digits == 0 || digits > 20 || serial[digits] != '/') return NULL;

    end = (char*)serial + digits;
    if (!ib_file_name_is_valid(end + 1)) return NULL;

    *pid = number;
    return end + 1;
}

static int compare_names(const void* a, const void* b) { return strcmp(a, b); }

/* Sort the names wanted and keep each once. */
static void sort_names(ib_bridge_requests_t* requests) {
    if (requests->name_count == 0) return;

    qsort(requests->names, requests->name_count, sizeof(requests->names[0]), compare_names);

    size_t kept = 1;
    for (size_t i = 1; i < requests->name_count; i++) {
        if (strcmp(requests->names[i], requests->names[kept - 1]) != 0) memmove(requests->names[kept++], requests->names[i], sizeof(requests->names[0]));
    }
    requests->name_count = kept;
}

/* Write the list again with the lines that ask for a topic only, under a new id: the two together, so that a node whose
 * line arrived between the reading and this writing sees the new id and writes its line again. */
static void clean(ib_bridge_requests_t* requests) {
    sm_writer_t writer;
    size_t used = 0;

    sm_writer_begin(&writer, requests->cleaned, IB_BRIDGE_REQUESTS_SIZE, SM_TYPE_DICT, (uint32_t)requests->key_count);
    for (size_t i = 0; i < requests->key_count; i++) {
        sm_put_string(&writer, requests->keys[i], strlen(requests->keys[i]));
        sm_put_bool(&writer, true);
    }
    if (sm_writer_end(&writer, &used) != SM_ERR_OK) return;

    uint64_t id = requests->id + 1;
    sm_item_t items[] = {
        sm_item_uint(IB_REQUEST_FIELD_ID, id),
        sm_item_dict(IB_REQUEST_FIELD_WANTED, requests->cleaned, used),
    };

    /* A cleaning that is refused is tried again at the next reading. */
    if (sm_write_group(requests->sm, items, 2) == SM_ERR_OK) requests->id = id;
}

/* ---- Internal API ---- */

ib_err_t ib_bridge_requests_start(ib_bridge_requests_t** requests) {
    ib_error_clear_message();

    ib_bridge_requests_t* result = calloc(1, sizeof(*result));
    if (result) result->bytes = malloc(IB_BRIDGE_REQUESTS_SIZE);
    if (result) result->cleaned = malloc(IB_BRIDGE_REQUESTS_SIZE);

    if (!result || !result->bytes || !result->cleaned) {
        ib_bridge_requests_stop(result);
        return ib_error_refuse(IB_ERR_NO_MEMORY, "The request list: not enough memory");
    }

    ib_err_t err = create_list(&result->sm);
    if (err != IB_OK) {
        ib_bridge_requests_stop(result);
        return err;
    }

    /* From now on the nodes write their lines. */
    result->id = new_id();
    sm_err_t code = sm_write_uint(result->sm, IB_REQUEST_FIELD_ID, result->id);
    if (code != SM_ERR_OK) {
        ib_bridge_requests_stop(result);
        return ib_error_refuse(ib_error_from_sm(code), "The request list can't be written");
    }

    *requests = result;
    return IB_OK;
}

void ib_bridge_requests_stop(ib_bridge_requests_t* requests) {
    if (!requests) return;

    sm_close(requests->sm);
    free(requests->bytes);
    free(requests->cleaned);
    free(requests->names);
    free(requests->keys);
    free(requests);
}

ib_err_t ib_bridge_requests_read(ib_bridge_requests_t* requests, ib_bridge_wanted_t* wanted) {
    if (!requests || !wanted) return IB_ERR_INVALID_ARGUMENT;

    size_t used = 0;
    bool is_none = false;
    uint32_t pairs = 0;
    sm_cursor_t cursor;

    sm_err_t code = sm_read_dict(requests->sm, IB_REQUEST_FIELD_WANTED, requests->bytes, IB_BRIDGE_REQUESTS_SIZE, &used, &is_none);
    if (code == SM_ERR_OK && !is_none) code = sm_cursor_begin(&cursor, requests->bytes, used, SM_TYPE_DICT, &pairs);
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The request list can't be read");

    requests->name_count = 0;
    requests->key_count = 0;

    char key[IB_REQUEST_KEY_SIZE] = "";
    size_t stale = 0;
    bool done = is_none;

    while (!done) {
        sm_element_t element;

        code = sm_cursor_next(&cursor, &element, &done);
        if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The request list can't be read");
        if (done) break;

        /* Inside a value that is a container: no line has one, its line is counted when its value was met. */
        if (element.depth != 1) continue;

        if (element.is_key) {
            /* A key that is no text, or too long for a line, is kept as "": no line. */
            key[0] = '\0';
            if (element.tag == SM_TYPE_STRING && element.size < sizeof(key)) {
                memcpy(key, element.bytes, element.size);
                key[element.size] = '\0';
            }
            continue;
        }

        long pid = 0;
        const char* name = parse_key(key, &pid);
        bool asks = name && element.tag == SM_TYPE_BOOL && element.value.b && is_alive(pid);

        if (!asks) {
            stale++;
            continue;
        }

        if (!make_room((void**)&requests->names, requests->name_count, &requests->name_capacity, sizeof(requests->names[0])) ||
            !make_room((void**)&requests->keys, requests->key_count, &requests->key_capacity, sizeof(requests->keys[0])))
            return ib_error_refuse(IB_ERR_NO_MEMORY, "The request list: not enough memory");

        snprintf(requests->names[requests->name_count++], sizeof(requests->names[0]), "%s", name);
        snprintf(requests->keys[requests->key_count++], sizeof(requests->keys[0]), "%s", key);
    }

    sort_names(requests);

    /* Also when the list is half full: the lines that ask for nothing are the only room to win. */
    if (stale > IB_BRIDGE_REQUESTS_STALE_MAX || (stale > 0 && used > IB_BRIDGE_REQUESTS_SIZE / 2)) clean(requests);

    wanted->names = (const char (*)[IB_NAME_MAX_LENGTH + 1]) requests->names;
    wanted->count = requests->name_count;
    return IB_OK;
}

uint64_t ib_bridge_requests_id(const ib_bridge_requests_t* requests) { return requests->id; }
