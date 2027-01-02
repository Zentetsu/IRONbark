/*
 * imports.c — the side of the guests: the topics the nodes of this machine want, and the copies made of them.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5 to §8.
 */
#include "imports/imports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "copy/copy.h"
#include "error/error.h"
#include "vendor/cjson/cJSON.h"

/** What one peer was told about one topic. Kept after a DROP: messages that it sent before it knew may still come. */
typedef struct {
    ib_bridge_connection_t* peer;
    bool is_asked;    /* WANT was sent, and no DROP after it */
    bool is_host;     /* it sent the definition, and no GONE after it: its VALUES are those of its topic */
    int64_t again_at; /* when to send WANT again; 0: not planned */
} ask_t;

typedef struct {
    char name[IB_NAME_MAX_LENGTH + 1];
    bool is_wanted;
    bool is_conflict; /* two peers host it: no copy until it is no longer wanted */

    ask_t* asks; /* one per peer */
    size_t ask_count;
    size_t ask_room;

    ib_bridge_copy_t* copy;
    ib_bridge_connection_t* from; /* the peer the copy comes from */
} import_t;

struct ib_bridge_imports {
    const ib_bridge_reporter_t* reporter;

    import_t** list; /* sorted by name */
    size_t count;
    size_t room;

    ib_bridge_connection_t** peers;
    size_t peer_count;
    size_t peer_room;
};

/* ---- Helpers ---- */

/* Make room for one more element of an array. */
static bool make_room(void** array, size_t count, size_t* room, size_t element_size) {
    if (count < *room) return true;

    size_t wider = *room ? *room * 2 : 8;
    void* moved = realloc(*array, wider * element_size);
    if (!moved) return false;

    *array = moved;
    *room = wider;
    return true;
}

/* Where a topic is in the list, or where it would be. */
static size_t position_of(const ib_bridge_imports_t* imports, const char* name, bool* found) {
    size_t low = 0;
    size_t high = imports->count;

    *found = false;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        int order = strcmp(imports->list[middle]->name, name);

        if (order == 0) {
            *found = true;
            return middle;
        }
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static import_t* find(const ib_bridge_imports_t* imports, const char* name) {
    bool found = false;
    size_t position = position_of(imports, name, &found);

    return found ? imports->list[position] : NULL;
}

/* Find a topic, or add it; NULL when there is not enough memory. */
static import_t* find_or_add(ib_bridge_imports_t* imports, const char* name) {
    bool found = false;
    size_t position = position_of(imports, name, &found);

    if (found) return imports->list[position];
    if (!make_room((void**)&imports->list, imports->count, &imports->room, sizeof(imports->list[0]))) return NULL;

    import_t* import = calloc(1, sizeof(*import));
    if (!import) return NULL;
    snprintf(import->name, sizeof(import->name), "%s", name);

    memmove(&imports->list[position + 1], &imports->list[position], (imports->count - position) * sizeof(imports->list[0]));
    imports->list[position] = import;
    imports->count++;
    return import;
}

static void free_import(import_t* import) {
    ib_bridge_copy_stop(import->copy);
    free(import->asks);
    free(import);
}

/* Forget the topics that are no longer wanted and of which no peer knows anything. */
static void sweep(ib_bridge_imports_t* imports) {
    size_t kept = 0;

    for (size_t i = 0; i < imports->count; i++) {
        import_t* import = imports->list[i];

        if (import->is_wanted || import->ask_count > 0)
            imports->list[kept++] = import;
        else
            free_import(import);
    }
    imports->count = kept;
}

static ask_t* find_ask(import_t* import, const ib_bridge_connection_t* peer) {
    for (size_t i = 0; import && i < import->ask_count; i++) {
        if (import->asks[i].peer == peer) return &import->asks[i];
    }
    return NULL;
}

/* Ask a peer for a topic, once. */
static void ask(import_t* import, ib_bridge_connection_t* peer) {
    ask_t* known = find_ask(import, peer);

    if (!known) {
        if (!make_room((void**)&import->asks, import->ask_count, &import->ask_room, sizeof(import->asks[0]))) {
            ib_bridge_connection_fail(peer, "not enough memory"); /* asked again when it is back */
            return;
        }
        known = &import->asks[import->ask_count++];
        *known = (ask_t){.peer = peer};
    }
    if (known->is_asked) return;

    known->is_asked = true;
    known->again_at = 0;
    ib_bridge_connection_send(peer, IB_BRIDGE_WANT, import->name, NULL, 0);
}

/* Tell a peer to stop sending a topic. */
static void drop(import_t* import, ask_t* known) {
    known->again_at = 0;
    if (!known->is_asked) return;

    known->is_asked = false;
    ib_bridge_connection_send(known->peer, IB_BRIDGE_DROP, import->name, NULL, 0);
}

static void stop_copy(ib_bridge_imports_t* imports, import_t* import) {
    if (!import->copy) return;

    ib_bridge_copy_stop(import->copy);
    import->copy = NULL;
    ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_COPY_STOPPED, import->name, import->from->address, NULL);
    import->from = NULL;
}

/* Tell whether a definition is one of this topic. The name in the message is the one that was checked; the copy takes
 * the one in the definition. */
static bool is_definition_of(const ib_bridge_message_t* message) {
    cJSON* definition = cJSON_ParseWithLength((const char*)message->body, message->body_size);
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(definition, "name");
    bool same = cJSON_IsString(name) && strcmp(name->valuestring, message->name) == 0;

    cJSON_Delete(definition);
    return same;
}

/* ---- Internal API ---- */

ib_bridge_imports_t* ib_bridge_imports_new(const ib_bridge_reporter_t* reporter) {
    ib_bridge_imports_t* result = calloc(1, sizeof(*result));

    if (result) result->reporter = reporter;
    return result;
}

void ib_bridge_imports_free(ib_bridge_imports_t* imports) {
    if (!imports) return;

    for (size_t i = 0; i < imports->count; i++) free_import(imports->list[i]);
    free(imports->list);
    free(imports->peers);
    free(imports);
}

void ib_bridge_imports_want(ib_bridge_imports_t* imports, const ib_bridge_wanted_t* wanted) {
    /* Both lists are sorted: one pass finds what ended. */
    size_t next = 0;
    for (size_t i = 0; i < imports->count; i++) {
        import_t* import = imports->list[i];

        while (next < wanted->count && strcmp(wanted->names[next], import->name) < 0) next++;
        bool still = next < wanted->count && strcmp(wanted->names[next], import->name) == 0;
        if (!import->is_wanted || still) continue;

        import->is_wanted = false;
        import->is_conflict = false;
        ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_NO_LONGER_WANTED, import->name, NULL, NULL);
        for (size_t j = 0; j < import->ask_count; j++) drop(import, &import->asks[j]);
        stop_copy(imports, import);
    }

    for (size_t i = 0; i < wanted->count; i++) {
        import_t* import = find_or_add(imports, wanted->names[i]);
        if (!import || import->is_wanted) continue; /* without memory: at the next reading of the list */

        import->is_wanted = true;
        ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_WANTED, import->name, NULL, NULL);
        for (size_t j = 0; j < imports->peer_count; j++) ask(import, imports->peers[j]);
    }

    sweep(imports);
}

void ib_bridge_imports_add_peer(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer) {
    if (!make_room((void**)&imports->peers, imports->peer_count, &imports->peer_room, sizeof(imports->peers[0]))) {
        ib_bridge_connection_fail(peer, "not enough memory");
        return;
    }
    imports->peers[imports->peer_count++] = peer;

    for (size_t i = 0; i < imports->count; i++) {
        import_t* import = imports->list[i];
        if (import->is_wanted && !import->is_conflict) ask(import, peer);
    }
}

void ib_bridge_imports_remove_peer(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer) {
    for (size_t i = 0; i < imports->peer_count; i++) {
        if (imports->peers[i] == peer) imports->peers[i--] = imports->peers[--imports->peer_count];
    }

    for (size_t i = 0; i < imports->count; i++) {
        import_t* import = imports->list[i];
        ask_t* known = find_ask(import, peer);

        if (import->from == peer) stop_copy(imports, import);
        if (known) *known = import->asks[--import->ask_count];
    }

    sweep(imports);
}

ib_err_t ib_bridge_imports_definition(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message) {
    import_t* import = find(imports, message->name);
    ask_t* known = find_ask(import, peer);

    if (!known) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "the definition of '%s', which was not asked for", message->name);
    if (!is_definition_of(message)) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "a definition of '%s' that is not one of this topic", message->name);

    known->is_host = true;
    if (!known->is_asked) return IB_OK; /* sent before the DROP arrived */

    if (import->copy && import->from != peer) {
        ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_CONFLICT, import->name, peer->address, NULL);
        import->is_conflict = true;
        for (size_t i = 0; i < import->ask_count; i++) drop(import, &import->asks[i]);
        stop_copy(imports, import);
        return IB_OK;
    }

    /* The same peer once more: asked, dropped and asked again faster than its first answer came. The last one counts. */
    stop_copy(imports, import);

    ib_err_t err = ib_bridge_copy_start((const char*)message->body, message->body_size, &import->copy);
    if (err != IB_OK) {
        drop(import, known);
        ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_TOPIC_REFUSED, import->name, peer->address, ib_last_error_message());
        return IB_OK;
    }

    import->from = peer;
    ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_COPY_STARTED, import->name, peer->address, NULL);
    return IB_OK;
}

ib_err_t ib_bridge_imports_values(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message, int64_t now, bool* taken) {
    import_t* import = find(imports, message->name);
    ask_t* known = find_ask(import, peer);

    *taken = known && known->is_host;
    if (!*taken || !import->copy || import->from != peer) return IB_OK; /* without a copy: sent before the DROP arrived */

    ib_err_t err = ib_bridge_copy_write(import->copy, message->body, message->body_size);
    if (err == IB_OK || err == IB_ERR_INVALID_ARGUMENT) return err;

    /* SharedMemory refused them (a guest holds the lock for too long, for example). These values will not come again:
     * the topic is asked anew, for all of them. */
    ib_bridge_report(imports->reporter, IB_BRIDGE_EVENT_TOPIC_REFUSED, import->name, peer->address, ib_last_error_message());
    drop(import, known);
    known->again_at = now + IB_BRIDGE_IMPORTS_AGAIN_MS;
    stop_copy(imports, import);
    return IB_OK;
}

ib_err_t ib_bridge_imports_gone(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message) {
    import_t* import = find(imports, message->name);
    ask_t* known = find_ask(import, peer);

    if (!known) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "the end of '%s', which was not asked for", message->name);

    known->is_host = false;
    if (import->from == peer) stop_copy(imports, import);
    return IB_OK;
}

void ib_bridge_imports_peer_wants(ib_bridge_imports_t* imports, ib_bridge_connection_t* peer, const char* name) {
    import_t* import = find(imports, name);
    ask_t* known = find_ask(import, peer);

    if (known && import->from != peer) known->is_host = false;
}

void ib_bridge_imports_round(ib_bridge_imports_t* imports, int64_t now) {
    for (size_t i = 0; i < imports->count; i++) {
        import_t* import = imports->list[i];

        for (size_t j = 0; j < import->ask_count; j++) {
            if (import->asks[j].again_at != 0 && now >= import->asks[j].again_at) ask(import, import->asks[j].peer);
        }

        if (!import->copy || ib_bridge_connection_is_busy(import->from)) continue;

        const uint8_t* bytes = NULL;
        size_t size = 0;
        bool any = false;

        /* A reading that fails is done again at the next round: the changes are still there. */
        if (ib_bridge_copy_changes(import->copy, &bytes, &size, &any) == IB_OK && any) ib_bridge_connection_send(import->from, IB_BRIDGE_VALUES, import->name, bytes, size);
    }
}

bool ib_bridge_imports_is_empty(const ib_bridge_imports_t* imports) { return imports->count == 0; }

bool ib_bridge_imports_has_copy(const ib_bridge_imports_t* imports, const char* name) {
    const import_t* import = find(imports, name);

    return import && import->copy;
}

void ib_bridge_imports_measure(const ib_bridge_imports_t* imports, ib_bridge_measures_t* measures, int64_t wait) {
    for (size_t i = 0; i < imports->count; i++) {
        const import_t* import = imports->list[i];

        if (!import->copy) continue;

        ib_bridge_measures_heard(measures, import->name, import->from->heard_at);
        if (import->from->round_trip > 0) ib_bridge_measures_delay(measures, import->name, wait + import->from->round_trip / 2);
    }
}
