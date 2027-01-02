/*
 * node.c — a node and the list of its topics; creates and closes them, all or nothing.
 *
 * Spec: docs/spec/6 - C API.md, §3 and §4.
 */
#include "node/node.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "error/error.h"
#include "file/file.h"
#include "presence/presence.h"
#include "request/request.h"
#include "starter/starter.h"
#include "status/status.h"
#include "topic/topic.h"

struct ib_node {
    char* name;
    ib_topic_t** topics; /* hosted and guest, in the order they were added */
    size_t count;
    size_t capacity;

    ib_topic_t* requests; /* the request list of the bridge, as a guest: made with the first guest topic */
    ib_status_t status;   /* the status of the bridge: looked at when the age or the delay of a topic is asked */

    int presence; /* the lock that says to the bridge that this node is there; -1: none */
};

/* ---- Helpers ---- */

static ib_topic_t* find(const ib_node_t* node, const char* name) {
    for (size_t i = 0; i < node->count; i++) {
        if (strcmp(ib_topic_name(node->topics[i]), name) == 0) return node->topics[i];
    }
    return NULL;
}

/* Make room for one more topic: done before the topic is created, so that adding it afterwards can't fail. */
static ib_err_t make_room(ib_node_t* node) {
    if (node->count < node->capacity) return IB_OK;

    size_t capacity = node->capacity ? node->capacity * 2 : 8;
    ib_topic_t** topics = realloc(node->topics, capacity * sizeof(*topics));
    if (!topics) return ib_error_refuse(IB_ERR_NO_MEMORY, "The node '%s': not enough memory", node->name);

    node->topics = topics;
    node->capacity = capacity;
    return IB_OK;
}

/* The names of the request list and of the status of the bridge are no names for a topic. `code`: IB_ERR_INVALID_NAME for
 * a name given by a call, IB_ERR_INVALID_FILE for one read in a node file (spec 5). */
static ib_err_t check_not_reserved(const ib_node_t* node, const char* name, ib_err_t code) {
    if (!ib_topic_name_is_reserved(name)) return IB_OK;

    return ib_error_refuse(code, "The node '%s': '%s' is the name of the %s of the bridge, no topic may have it", node->name, name, strcmp(name, IB_STATUS_NAME) == 0 ? "status" : "request list");
}

/* What every addition of a topic starts with: the name is valid, and the node does not have it yet. */
static ib_err_t check_new_name(ib_node_t* node, const char* name) {
    ib_err_t err = check_not_reserved(node, name, IB_ERR_INVALID_NAME);
    if (err != IB_OK) return err;

    if (!ib_file_name_is_valid(name)) return ib_error_refuse(IB_ERR_INVALID_NAME, "The node '%s': '%s' is not a valid name of a topic", node->name, name);
    if (find(node, name)) return ib_error_refuse(IB_ERR_TOPIC_EXISTS, "The node '%s' has a topic '%s' already", node->name, name);

    return make_room(node);
}

/* Host a topic whose definition is known to be good for this name. */
static ib_err_t add_host(ib_node_t* node, const char* name, const char* definition_path) {
    ib_topic_t* topic = NULL;
    ib_err_t err = ib_topic_host(name, definition_path, &topic);
    if (err != IB_OK) return err;

    ib_topic_measure_with(topic, &node->status);
    node->topics[node->count++] = topic;
    return IB_OK;
}

/* Open a topic as a guest, with the request list of the bridge to ask for it when it is not on this machine. */
static ib_err_t add_guest(ib_node_t* node, const char* name) {
    ib_err_t err = IB_OK;

    if (!node->requests) {
        err = ib_topic_guest(IB_REQUEST_LIST_NAME, &node->requests);
        if (err != IB_OK) return err;
    }

    err = ib_topic_guest(name, &node->topics[node->count]);
    if (err != IB_OK) return err;

    ib_topic_measure_with(node->topics[node->count], &node->status);
    ib_topic_ask_through(node->topics[node->count++], node->requests);
    return IB_OK;
}

/*
 * Host a topic whose definition is a text: SharedMemory takes the path of a file only, so the text goes through a
 * temporary file, removed as soon as the topic is created (SharedMemory reads it once).
 */
static ib_err_t add_host_inline(ib_node_t* node, const char* name, const char* definition) {
    const char* folder = getenv("TMPDIR");
    char path[PATH_MAX];

    if (!folder || !folder[0]) folder = "/tmp";
    if (snprintf(path, sizeof(path), "%s/ironbark_XXXXXX", folder) >= (int)sizeof(path))
        return ib_error_refuse(IB_ERR_INVALID_FILE, "The topic '%s': the folder of temporary files has too long a name", name);

    int descriptor = mkstemp(path);
    if (descriptor == -1) return ib_error_refuse(IB_ERR_INVALID_FILE, "The topic '%s': no temporary file can be made in '%s': %s", name, folder, strerror(errno));

    size_t length = strlen(definition);
    ssize_t written = write(descriptor, definition, length);
    close(descriptor);

    ib_err_t err = IB_OK;
    if (written != (ssize_t)length) {
        err = ib_error_refuse(IB_ERR_INVALID_FILE, "The topic '%s': its definition can't be written in '%s'", name, folder);
    } else {
        err = add_host(node, name, path);
    }

    unlink(path);
    return err;
}

/* Make a node with no topic, that the bridge does not know of yet. */
static ib_err_t new_node(const char* name, ib_node_t** node) {
    if (!ib_file_name_is_valid(name)) return ib_error_refuse(IB_ERR_INVALID_NAME, "'%s' is not a valid name of a node", name);

    ib_node_t* result = calloc(1, sizeof(*result));
    size_t size = strlen(name) + 1;

    if (result) result->name = malloc(size);
    if (!result || !result->name) {
        free(result);
        return ib_error_refuse(IB_ERR_NO_MEMORY, "The node '%s': not enough memory", name);
    }
    memcpy(result->name, name, size);
    result->presence = -1;

    *node = result;
    return IB_OK;
}

/* What every node that is made ends with, once nothing can refuse it: it says that it is there, and the bridge is started
 * if this machine has one and it does not run (spec 4 §2). In this order: a bridge that stops looks for a node after it
 * ended its request list. Nothing of this stops a node. */
static void join_machine(ib_node_t* node) {
    ib_starter_start(ib_presence_begin(&node->presence) == IB_OK);
    ib_error_clear_message(); /* the node is made: what went wrong here is no error of it */
}

/* ---- Internal API ---- */

ib_err_t ib_node_new(const char* name, ib_node_t** node) {
    ib_error_clear_message();

    if (!name || !node) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No name or no result given for a node");
    ib_node_t* result = NULL;
    ib_err_t err = new_node(name, &result);
    if (err != IB_OK) return err;

    join_machine(result);
    *node = result;
    return IB_OK;
}

ib_err_t ib_node_new_from_file(const char* path, ib_node_t** node) {
    ib_error_clear_message();

    if (!path || !node) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No path or no result given for a node file");

    ib_file_t* file = NULL;
    ib_err_t err = ib_file_read(path, &file);
    if (err != IB_OK) return err;

    ib_node_t* result = NULL;
    err = new_node(file->name, &result);

    /* The file module has checked every name and every definition file: the topics are created as they are. */
    for (size_t i = 0; err == IB_OK && i < file->host_count; i++) {
        const ib_file_host_t* host = &file->hosts[i];

        err = check_not_reserved(result, host->name, IB_ERR_INVALID_FILE);
        if (err == IB_OK) err = make_room(result);
        if (err != IB_OK) break;
        err = host->definition ? add_host_inline(result, host->name, host->definition) : add_host(result, host->name, host->path);
    }
    for (size_t i = 0; err == IB_OK && i < file->guest_count; i++) {
        err = check_not_reserved(result, file->guests[i], IB_ERR_INVALID_FILE);
        if (err == IB_OK) err = make_room(result);
        if (err != IB_OK) break;
        err = add_guest(result, file->guests[i]);
    }

    ib_file_free(file);

    /* All or nothing: the topics already created are closed again. */
    if (err != IB_OK) {
        ib_node_end(result);
        return err;
    }

    join_machine(result);
    *node = result;
    return IB_OK;
}

void ib_node_end(ib_node_t* node) {
    if (!node) return;

    /* The topics first: a guest topic removes its line from the request list. */
    while (node->count > 0) ib_topic_close(node->topics[--node->count]);
    ib_topic_close(node->requests);
    ib_status_close(&node->status);
    ib_presence_end(node->presence);

    free(node->topics);
    free(node->name);
    free(node);
}

ib_err_t ib_node_add_host(ib_node_t* node, const char* name, const char* definition_path) {
    ib_error_clear_message();

    if (!node || !name || !definition_path) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No node, no name or no path given to host a topic");

    ib_err_t err = check_new_name(node, name);
    if (err != IB_OK) return err;

    err = ib_file_check_definition(definition_path, name);
    if (err != IB_OK) return err;

    return add_host(node, name, definition_path);
}

ib_err_t ib_node_add_guest(ib_node_t* node, const char* name) {
    ib_error_clear_message();

    if (!node || !name) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No node or no name given to open a topic");

    ib_err_t err = check_new_name(node, name);
    if (err != IB_OK) return err;

    return add_guest(node, name);
}

ib_err_t ib_node_find(ib_node_t* node, const char* name, ib_topic_t** topic) {
    if (!node || !name || !topic) return IB_ERR_INVALID_ARGUMENT;

    ib_topic_t* found = find(node, name);
    if (!found) return IB_ERR_UNKNOWN_TOPIC;

    *topic = found;
    return IB_OK;
}
