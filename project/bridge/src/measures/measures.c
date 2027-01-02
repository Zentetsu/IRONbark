/*
 * measures.c — the bridge's side of the status: hosts it, and publishes what was measured about each topic.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §9.
 */
#include "measures/measures.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "definition/definition.h"
#include "error/error.h"

typedef struct {
    char name[IB_NAME_MAX_LENGTH + 1];
    int64_t number;
} entry_t;

/** One dict of the status. */
typedef struct {
    entry_t* entries; /* given since the last publication */
    size_t count;
    size_t room;

    uint8_t* written; /* the dict as the status holds it: IB_STATUS_DICT_SIZE bytes */
    size_t written_size;
    uint8_t* next; /* the dict to write: as many */
    size_t next_size;
} dict_t;

struct ib_bridge_measures {
    sm_t* sm;
    dict_t heard;
    dict_t delay;
};

/* ---- Helpers ---- */

/* The nodes read and never write: SharedMemory refuses them. */
static const char DEFINITION[] = "{ \"version\": 2, \"name\": \"" IB_STATUS_NAME
                                 "\", \"config\": { \"consumer_write\": false }, \"fields\": ["
                                 "{ \"name\": \"" IB_STATUS_FIELD_HEARD
                                 "\", \"type\": \"dict\", \"max_size\": %d, \"default\": {} },"
                                 "{ \"name\": \"" IB_STATUS_FIELD_DELAY "\", \"type\": \"dict\", \"max_size\": %d, \"default\": {} } ] }";

static bool make_dict(dict_t* dict) {
    dict->written = malloc(IB_STATUS_DICT_SIZE);
    dict->next = malloc(IB_STATUS_DICT_SIZE);
    return dict->written && dict->next;
}

static void free_dict(dict_t* dict) {
    free(dict->entries);
    free(dict->written);
    free(dict->next);
}

/* Without memory the topic is left out: it has no number until the next round. */
static void add(dict_t* dict, const char* name, int64_t number) {
    if (dict->count == dict->room) {
        size_t wider = dict->room ? dict->room * 2 : 16;
        entry_t* moved = realloc(dict->entries, wider * sizeof(*moved));
        if (!moved) return;

        dict->entries = moved;
        dict->room = wider;
    }

    entry_t* entry = &dict->entries[dict->count++];
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->number = number;
}

/* By name; of one name, the largest number first. */
static int compare_entries(const void* a, const void* b) {
    const entry_t* first = a;
    const entry_t* second = b;
    int order = strcmp(first->name, second->name);

    return order != 0 ? order : (first->number < second->number) - (first->number > second->number);
}

/* Make the bytes of a dict from its entries, each name once, and forget the entries. */
static bool encode(dict_t* dict) {
    size_t kept = 0;
    sm_writer_t writer;

    if (dict->count > 1) qsort(dict->entries, dict->count, sizeof(dict->entries[0]), compare_entries);
    for (size_t i = 0; i < dict->count && kept < IB_STATUS_TOPICS_MAX; i++) {
        if (kept == 0 || strcmp(dict->entries[i].name, dict->entries[kept - 1].name) != 0) dict->entries[kept++] = dict->entries[i];
    }
    dict->count = 0;

    sm_writer_begin(&writer, dict->next, IB_STATUS_DICT_SIZE, SM_TYPE_DICT, (uint32_t)kept);
    for (size_t i = 0; i < kept; i++) {
        sm_put_string(&writer, dict->entries[i].name, strlen(dict->entries[i].name));
        sm_put_int(&writer, SM_DTYPE_INT64, dict->entries[i].number);
    }
    return sm_writer_end(&writer, &dict->next_size) == SM_ERR_OK;
}

static bool has_changed(const dict_t* dict) { return dict->next_size != dict->written_size || memcmp(dict->next, dict->written, dict->next_size) != 0; }

static void keep_written(dict_t* dict) {
    uint8_t* old = dict->written;

    dict->written = dict->next;
    dict->written_size = dict->next_size;
    dict->next = old;
}

/* ---- Internal API ---- */

ib_err_t ib_bridge_measures_start(ib_bridge_measures_t** measures) {
    char definition[sizeof(DEFINITION) + 32];
    ib_bridge_measures_t* result = calloc(1, sizeof(*result));

    if (!result || !make_dict(&result->heard) || !make_dict(&result->delay)) {
        ib_bridge_measures_stop(result);
        return ib_error_refuse(IB_ERR_NO_MEMORY, "The status: not enough memory");
    }

    int length = snprintf(definition, sizeof(definition), DEFINITION, IB_STATUS_DICT_SIZE, IB_STATUS_DICT_SIZE);
    ib_err_t err = ib_bridge_definition_create(definition, (size_t)length, &result->sm);
    if (err != IB_OK) {
        ib_bridge_measures_stop(result);
        return err;
    }

    *measures = result;
    return IB_OK;
}

void ib_bridge_measures_stop(ib_bridge_measures_t* measures) {
    if (!measures) return;

    sm_close(measures->sm);
    free_dict(&measures->heard);
    free_dict(&measures->delay);
    free(measures);
}

void ib_bridge_measures_heard(ib_bridge_measures_t* measures, const char* name, int64_t heard_at) { add(&measures->heard, name, heard_at); }

void ib_bridge_measures_delay(ib_bridge_measures_t* measures, const char* name, int64_t delay) { add(&measures->delay, name, delay); }

void ib_bridge_measures_publish(ib_bridge_measures_t* measures) {
    bool is_encoded = encode(&measures->heard);
    is_encoded = encode(&measures->delay) && is_encoded; /* both, so that both forget their entries */

    if (!is_encoded || (!has_changed(&measures->heard) && !has_changed(&measures->delay))) return;

    sm_item_t items[] = {
        sm_item_dict(IB_STATUS_FIELD_HEARD, measures->heard.next, measures->heard.next_size),
        sm_item_dict(IB_STATUS_FIELD_DELAY, measures->delay.next, measures->delay.next_size),
    };
    if (sm_write_group(measures->sm, items, 2) != SM_ERR_OK) return;

    keep_written(&measures->heard);
    keep_written(&measures->delay);
}
